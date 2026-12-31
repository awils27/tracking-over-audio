#include "passthrough.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

using Microsoft::WRL::ComPtr;

// Input frames after playback starts: ignore the first few, then average up to the end.
constexpr int kSettleStart = 15, kSettleEnd = 30;

static void check(HRESULT hr, const char* what) {
    if (hr == S_OK) return;
    char code[16];
    std::snprintf(code, sizeof code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string(what) + " failed (" + code + ")");
}

static std::vector<ComPtr<IDeckLink>> devices() {
    ComPtr<IDeckLinkIterator> it;
    if (FAILED(CoCreateInstance(__uuidof(CDeckLinkIterator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&it))))
        throw std::runtime_error("DeckLink driver not found: install Blackmagic Desktop Video");
    std::vector<ComPtr<IDeckLink>> v;
    for (ComPtr<IDeckLink> d; it->Next(d.ReleaseAndGetAddressOf()) == S_OK;) v.push_back(d);
    return v;
}
static LONGLONG attribute(IDeckLink* d, BMDDeckLinkAttributeID id) {
    ComPtr<IDeckLinkProfileAttributes> a;
    LONGLONG v = 0;
    if (SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&a)))) a->GetInt(id, &v);
    return v;
}
static bool flag(IDeckLink* d, BMDDeckLinkAttributeID id) {
    ComPtr<IDeckLinkProfileAttributes> a;
    BOOL v = FALSE;
    return SUCCEEDED(d->QueryInterface(IID_PPV_ARGS(&a))) && a->GetFlag(id, &v) == S_OK && v;
}
void listDevices() {
    const auto all = devices();
    if (all.empty()) std::puts("No DeckLink devices found.");
    for (size_t i = 0; i < all.size(); ++i) {
        BSTR name = nullptr;
        all[i]->GetDisplayName(&name);
        std::printf("%zu: %ls%s\n", i, name ? name : L"", attribute(all[i].Get(), BMDDeckLinkDuplex) == bmdDuplexFull ? "" : " (cannot capture and play at once)");
        SysFreeString(name);
    }
}

Passthrough::Passthrough(int inDevice, int outDevice, int preroll, AudioCallback cb) : preroll_(preroll), onAudio_(std::move(cb)) {
    const auto all = devices();
    if (inDevice >= int(all.size()) || outDevice >= int(all.size()))
        throw std::runtime_error("no such DeckLink device, see --list");
    IDeckLink *in = all[inDevice].Get(), *out = all[outDevice].Get();
    if (in == out && attribute(in, BMDDeckLinkDuplex) != bmdDuplexFull)
        throw std::runtime_error("this device cannot capture and play at once: choose another with --out");
    if (!flag(in, BMDDeckLinkSupportsInputFormatDetection))
        throw std::runtime_error("the input device does not support input format detection");
    check(in->QueryInterface(IID_PPV_ARGS(&in_)), "opening input");
    check(out->QueryInterface(IID_PPV_ARGS(&out_)), "opening output");
    const auto most = std::min(attribute(in, BMDDeckLinkMaximumAudioChannels), attribute(out, BMDDeckLinkMaximumAudioChannels));
    channels_ = most >= 16 ? 16 : 8;
    if (most < 8) throw std::runtime_error("the device does not have enough audio channels");
}

Passthrough::~Passthrough() {
    in_->StopStreams();
    in_->SetCallback(nullptr);
    in_->DisableVideoInput();
    in_->DisableAudioInput();
    stopOutput();
    out_->SetScheduledFrameCompletionCallback(nullptr);
}

void Passthrough::start() {
    check(out_->SetScheduledFrameCompletionCallback(this), "setting output callback");
    check(in_->SetCallback(this), "setting input callback");
    check(in_->EnableVideoInput(mode_, format_, bmdVideoInputEnableFormatDetection), "enabling video input (is it in use by another app?)");
    check(in_->EnableAudioInput(bmdAudioSampleRate48kHz, bmdAudioSampleType32bitInteger, channels_), "enabling audio input");
    check(in_->StartStreams(), "starting capture");
}

std::string Passthrough::status() const {
    return std::string(signal_ ? "" : "[no input]  ") + "frames " + std::to_string(frames_) + "  late/dropped " +
           std::to_string(bad_) + "  resyncs " + std::to_string(resyncs_);
}

HRESULT Passthrough::QueryInterface(REFIID iid, void** p) {
    if (iid == __uuidof(IUnknown) || iid == __uuidof(IDeckLinkInputCallback)) *p = static_cast<IDeckLinkInputCallback*>(this);
    else if (iid == __uuidof(IDeckLinkVideoOutputCallback)) *p = static_cast<IDeckLinkVideoOutputCallback*>(this);
    else { *p = nullptr; return E_NOINTERFACE; }
    return S_OK;
}

HRESULT Passthrough::VideoInputFormatChanged(BMDVideoInputFormatChangedEvents, IDeckLinkDisplayMode* m, BMDDetectedVideoInputFormatFlags flags) {
    const BMDPixelFormat format = flags & bmdDetectedVideoInputRGB444 ? bmdFormat10BitRGB : bmdFormat10BitYUV;
    if (m->GetDisplayMode() == mode_ && format == format_) return S_OK;
    mode_ = m->GetDisplayMode();
    format_ = format;
    in_->PauseStreams();
    stopOutput();
    if (in_->EnableVideoInput(mode_, format_, bmdVideoInputEnableFormatDetection) != S_OK)
        std::fprintf(stderr, "\ncannot capture the detected input format\n");
    in_->FlushStreams();
    in_->StartStreams();
    return S_OK;
}

bool Passthrough::startOutput() {
    ComPtr<IDeckLinkDisplayMode> m;
    if (out_->GetDisplayMode(mode_, &m) == S_OK) m->GetFrameRate(&duration_, &scale_);
    // RP188 carries the input's timecode through. Not every device and mode allows it.
    const bool ok = m && (out_->EnableVideoOutput(mode_, bmdVideoOutputRP188) == S_OK ||
                          out_->EnableVideoOutput(mode_, bmdVideoOutputFlagDefault) == S_OK) &&
        out_->EnableAudioOutput(bmdAudioSampleRate48kHz, bmdAudioSampleType32bitInteger, channels_, bmdAudioOutputStreamTimestamped) == S_OK &&
        out_->BeginAudioPreroll() == S_OK;
    if (!ok) {
        std::fprintf(stderr, "\ncannot start the output in this format (is it in use, or is the mode unsupported?)\n");
        out_->DisableAudioOutput();
        out_->DisableVideoOutput();
        outputFailed_ = true;  // retried when the input format changes
        return false;
    }
    frame_ = audioPos_ = 0;
    settleFrames_ = dropFrames_ = 0;
    settleSum_ = 0;
    playing_ = false;
    outputOn_ = true;
    return true;
}

void Passthrough::stopOutput() {
    outputFailed_ = false;
    if (!outputOn_) return;
    if (playing_) {
        std::unique_lock lock(m_);
        hasStopped_ = false;
        lock.unlock();
        out_->StopScheduledPlayback(0, nullptr, scale_);
        lock.lock();
        stopped_.wait_for(lock, std::chrono::seconds(1), [&] { return hasStopped_; });
    }
    out_->DisableAudioOutput();
    out_->DisableVideoOutput();
    outputOn_ = playing_ = false;
}

// Keeps the output buffer near its target when input and output clocks differ. Returns false to drop this input frame.
bool Passthrough::holdBuffer() {
    BMDTimeValue now = 0;
    double speed = 0;
    if (out_->GetScheduledStreamTime(scale_, &now, &speed) != S_OK) return true;
    const double ahead = double(frame_ * duration_ - now) / double(duration_);  // frames
    if (ahead < 0.25) {  // ran dry: skip forward and settle again
        ++resyncs_;
        skipForward(now / duration_ + preroll_);
        settleFrames_ = dropFrames_ = 0;
        settleSum_ = 0;
        return true;
    }
    if (dropFrames_ > 0) { --dropFrames_; return false; }
    if (settleFrames_ == kSettleEnd) {
        if (ahead <= preroll_ + 2) return true;
        ++resyncs_;  // too full
        return false;
    }
    if (++settleFrames_ > kSettleStart) settleSum_ += ahead;
    if (settleFrames_ < kSettleEnd) return true;
    const int excess = int(std::lround(settleSum_ / (kSettleEnd - kSettleStart) - preroll_));
    if (excess < 0) skipForward(frame_ - excess);  // the output repeats a frame while the buffer grows
    if (excess <= 0) return true;
    dropFrames_ = excess - 1;  // this input frame is the first one dropped
    return false;
}

HRESULT Passthrough::VideoInputFrameArrived(IDeckLinkVideoInputFrame* video, IDeckLinkAudioInputPacket* packet) {
    if (!video) return S_OK;
    signal_ = !(video->GetFlags() & bmdFrameHasNoInputSource);
    if (!outputOn_ && (!signal_ || outputFailed_ || !startOutput())) return S_OK;
    ++frames_;

    // Copy the frame's audio, or make silence so tracking can still be embedded.
    void* bytes = nullptr;
    if (packet && packet->GetBytes(&bytes) == S_OK && packet->GetSampleFrameCount() > 0) {
        const auto* p = static_cast<const int32_t*>(bytes);
        audio_.assign(p, p + size_t(packet->GetSampleFrameCount()) * channels_);
    } else {
        audio_.assign(size_t(audioAt(frame_ + 1) - audioAt(frame_)) * channels_, 0);
    }
    onAudio_({audio_.data(), channels_, audio_.size() / channels_});

    if (playing_ && !holdBuffer()) return S_OK;

    // Keep audio locked to its video frame. Normal 1601/1602 cadence stays inside the tolerance.
    const int64_t error = audioPos_ - audioAt(frame_);
    if (error > 64) audio_.resize(audio_.size() - std::min(audio_.size(), size_t(error) * channels_));
    else if (error < -64) audioPos_ = audioAt(frame_);

    if (out_->ScheduleVideoFrame(video, frame_ * duration_, duration_, scale_) != S_OK) ++bad_;
    unsigned written = 0;
    const unsigned samples = unsigned(audio_.size() / channels_);
    if (samples && (out_->ScheduleAudioSamples(audio_.data(), samples, audioPos_, 48000, &written) != S_OK || written != samples))
        ++bad_;
    audioPos_ += samples;
    ++frame_;

    if (!playing_ && frame_ >= preroll_) {
        out_->EndAudioPreroll();
        playing_ = out_->StartScheduledPlayback(0, scale_, 1.0) == S_OK;
        if (!playing_) std::fprintf(stderr, "\ncannot start playback\n");
    }
    return S_OK;
}

HRESULT Passthrough::ScheduledFrameCompleted(IDeckLinkVideoFrame*, BMDOutputFrameCompletionResult r) {
    if (r == bmdOutputFrameDisplayedLate || r == bmdOutputFrameDropped) ++bad_;
    return S_OK;
}
HRESULT Passthrough::ScheduledPlaybackHasStopped() {
    { std::lock_guard lock(m_); hasStopped_ = true; }
    stopped_.notify_all();
    return S_OK;
}
