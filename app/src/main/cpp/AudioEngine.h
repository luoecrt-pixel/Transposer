#pragma once

#include "DspTypes.h"
#include "DitherAndLimiter.h"
#include "rubberband/RubberBandStretcher.h"
#include "signalsmith-stretch.h"
#include <oboe/Oboe.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class AudioEngine : public oboe::AudioStreamDataCallback {
public:
    AudioEngine();
    ~AudioEngine() override;

    bool loadFile(
        const std::string& path,
        const std::string& extLower,
        const std::string& overrideCodec,
        bool overrideLossy,
        std::string& outError
    );

    void setPlaying(bool play);
    bool isPlaying() const { return playing_.load(); }
    void seekToFrame(int64_t frame);
    int64_t getCurrentFrame() const { return static_cast<int64_t>(readPos_.load()); }
    int64_t getTotalFrames() const { return master_.frames(); }
    AudioTrackInfo getTrackInfo() const { return trackInfo_; }
    std::vector<float> getWaveformPeaks(int numBins) const;
    void setLoop(bool enabled, int64_t startFrame, int64_t endFrame);
    void updateParams(const DspParams& newParams);

    bool exportOffline(
        const std::string& outputPath,
        const ExportConfig& config,
        std::string& outError
    );

    float getExportProgress() const { return exportProgress_.load(); }
    void cancelExport() { exportCancel_.store(true); }

    oboe::DataCallbackResult onAudioReady(
        oboe::AudioStream* audioStream,
        void* audioData,
        int32_t numFrames
    ) override;

private:
    void openStream(int sampleRate);
    void closeStream();
    void rebuildStretchersLocked(const DspParams& p);
    static RubberBand::RubberBandStretcher::Options buildRubberBandOptions(const DspParams& p, bool offline);

    std::shared_ptr<oboe::AudioStream> stream_;
    AudioBufferStereo master_;
    AudioTrackInfo trackInfo_;

    std::mutex dspMutex_;
    std::mutex paramMutex_;
    DspParams activeParams_;
    DspParams pendingParams_;
    bool paramsDirty_ = false;

    std::unique_ptr<RubberBand::RubberBandStretcher> rb_;
    std::unique_ptr<signalsmith::stretch::SignalsmithStretch<float>> ss_;

    SimpleReverb reverb_;
    PeakLimiter limiter_;

    std::atomic<bool> playing_{false};
    std::atomic<double> readPos_{0.0};
    double ssFracAccum_ = 0.0;

    std::atomic<bool> loopEnabled_{false};
    std::atomic<int64_t> loopStart_{0};
    std::atomic<int64_t> loopEnd_{0};

    std::atomic<float> exportProgress_{0.0f};
    std::atomic<bool> exportCancel_{false};

    // Scratch buffers for real-time callback
    std::vector<float> inL_, inR_, outL_, outR_;
};
