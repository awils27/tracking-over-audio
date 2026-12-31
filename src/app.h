// Shared by both apps: command-line options and the run-until-Ctrl+C loop.
#pragma once
#include "net.h"
#include "passthrough.h"
#include <cstdio>
#include <deque>
#include <map>
#include <optional>

struct Args {
    std::map<std::string, std::string> v;
    Args(int argc, char** argv, const char* usage, std::map<std::string, std::string> defaults) : v(std::move(defaults)) {
        for (int i = 1; i < argc; ++i) {
            const std::string a = argv[i];
            if (a == "--help") { std::puts(usage); std::exit(0); }
            if (a == "--list") { listDevices(); std::exit(0); }
            if (!v.count(a)) throw std::runtime_error("unknown option " + a + ", see --help");
            if (++i == argc) throw std::runtime_error(a + " needs a value");
            v[a] = argv[i];
        }
    }
    const std::string& operator[](const char* k) const { return v.at(k); }
    int num(const char* k, int lo, int hi) const {
        size_t used = 0;
        int n = 0;
        try { n = std::stoi(v.at(k), &used); } catch (const std::exception&) {}
        if (!used || used != v.at(k).size() || n < lo || n > hi)
            throw std::runtime_error(std::string(k) + " must be a number from " + std::to_string(lo) + " to " + std::to_string(hi));
        return n;
    }
    // Zero-based audio channels that carry tracking.
    std::pair<int, int> channels() const {
        int l = 0, r = 0;
        if (std::sscanf(v.at("--channels").c_str(), "%d,%d", &l, &r) != 2 || l < 1 || r < 1 || l > 16 || r > 16 || l == r)
            throw std::runtime_error("--channels needs two different channels, such as 7,8");
        return {l - 1, r - 1};
    }
};

// Delays tracking by a whole number of video frames. Push once per frame.
template <class T> class DelayLine {
public:
    explicit DelayLine(int frames) : q_(size_t(frames)) {}
    std::optional<T> push(std::optional<T> t) {
        q_.push_back(t);
        t = q_.front();
        q_.pop_front();
        return t;
    }
private:
    std::deque<std::optional<T>> q_;
};

inline HANDLE quitEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);

// App needs onAudio(AudioFrame) and status().
template <class App> int runApp(int argc, char** argv, const char* usage, std::map<std::string, std::string> defaults) {
    try {
        if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) throw std::runtime_error("cannot start COM");
        const Args args(argc, argv, usage, std::move(defaults));
        Winsock winsock;
        App app(args);
        const int in = args.num("--in", 0, 99), out = args["--out"].empty() ? in : args.num("--out", 0, 99);
        Passthrough pass(in, out, args.num("--preroll", 2, 30), [&](const AudioFrame& a) { app.onAudio(a); });
        SetConsoleCtrlHandler([](DWORD) -> BOOL { SetEvent(quitEvent); return TRUE; }, TRUE);
        pass.start();
        std::puts("Running. Press Ctrl+C to stop.");
        while (WaitForSingleObject(quitEvent, 1000) == WAIT_TIMEOUT) {
            std::printf("\r%s  %s    ", pass.status().c_str(), app.status().c_str());
            std::fflush(stdout);
        }
        std::puts("\nStopping.");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "error: %s\n", e.what());
        return 1;
    }
}
