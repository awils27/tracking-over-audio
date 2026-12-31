// SDI in -> audio callback -> SDI out, on one full-duplex DeckLink device or two devices.
#pragma once
#include <winsock2.h>  // must come before windows.h
#include "DeckLinkAPI_h.h"
#include <wrl/client.h>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

// Interleaved 32-bit audio belonging to one video frame, editable in place.
struct AudioFrame { int32_t* data; unsigned channels; size_t samples; };
using AudioCallback = std::function<void(const AudioFrame&)>;

void listDevices();

class Passthrough : public IDeckLinkInputCallback, public IDeckLinkVideoOutputCallback {
public:
    Passthrough(int inDevice, int outDevice, int preroll, AudioCallback);
    ~Passthrough();
    void start();
    std::string status() const;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override;
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }  // lifetime is owned by the caller
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE VideoInputFormatChanged(BMDVideoInputFormatChangedEvents, IDeckLinkDisplayMode*, BMDDetectedVideoInputFormatFlags) override;
    HRESULT STDMETHODCALLTYPE VideoInputFrameArrived(IDeckLinkVideoInputFrame*, IDeckLinkAudioInputPacket*) override;
    HRESULT STDMETHODCALLTYPE ScheduledFrameCompleted(IDeckLinkVideoFrame*, BMDOutputFrameCompletionResult) override;
    HRESULT STDMETHODCALLTYPE ScheduledPlaybackHasStopped() override;

private:
    bool startOutput();
    void stopOutput();
    bool holdBuffer();
    void skipForward(int64_t frame) { frame_ = frame; audioPos_ = audioAt(frame); }
    int64_t audioAt(int64_t frame) const { return frame * duration_ * 48000 / scale_; }

    const int preroll_;  // output buffer target, frames
    AudioCallback onAudio_;
    Microsoft::WRL::ComPtr<IDeckLinkInput> in_;
    Microsoft::WRL::ComPtr<IDeckLinkOutput> out_;
    unsigned channels_ = 8;
    BMDDisplayMode mode_ = bmdModeHD1080p25;
    BMDPixelFormat format_ = bmdFormat10BitYUV;
    BMDTimeValue duration_ = 1;
    BMDTimeScale scale_ = 25;
    int64_t frame_ = 0, audioPos_ = 0;  // next output frame and output sample
    // Playback starts with an unpredictable buffer level, so it is measured and corrected once.
    int settleFrames_ = 0, dropFrames_ = 0;
    double settleSum_ = 0;
    bool outputOn_ = false, playing_ = false, outputFailed_ = false, hasStopped_ = false;
    std::vector<int32_t> audio_;
    std::mutex m_;
    std::condition_variable stopped_;
    std::atomic<bool> signal_{false};
    std::atomic<uint64_t> frames_{0}, bad_{0}, resyncs_{0};
};
