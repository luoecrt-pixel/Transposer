#pragma once

#include "CreativeDsp.h"
#include "DspTypes.h"
#include "DitherAndLimiter.h"
#include "rubberband/RubberBandStretcher.h"
#include "signalsmith-stretch.h"
#include <oboe/Oboe.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class MultibandPitchShifter {
public:
    static constexpr int32_t kMaxBlock = 256;

    void prepare(int sampleRate, bool highQuality);
    void reset();
    int totalLatency() const;
    void processBlock(
        float* l, float* r, int32_t numFrames,
        float targetLow, float targetMid, float targetHigh,
        bool immediate = false
    );

private:
    using SS = signalsmith::stretch::SignalsmithStretch<float>;

    int sampleRate_ = 48000;
    float tonalityLimit_ = 0.2f;
    Lr4Crossover3Band crossover_;
    std::unique_ptr<SS> bands_[3];
    float smoothedSt_[3]{0.0f, 0.0f, 0.0f};
    float appliedSt_[3]{999.0f, 999.0f, 999.0f};

    std::vector<float> inL_[3], inR_[3], outL_[3], outR_[3];
};

class AudioEngine : public oboe::AudioStreamDataCallback, public oboe::AudioStreamErrorCallback {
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
    int64_t getCurrentFrame() const {
        int64_t ps = pendingSeek_.load();
        int64_t rtFrame = (ps >= 0) ? ps : static_cast<int64_t>(readPos_.load());
        return rtToMasterFrame(rtFrame);
    }
    int64_t getTotalFrames() const { return totalFrames_.load(); }
    AudioTrackInfo getTrackInfo() const { return trackInfo_; }
    std::vector<float> getWaveformPeaks(int numBins) const;

    void setLoop(bool enabled, int64_t startFrame, int64_t endFrame);
    void updateParams(const DspParams& newParams);
    void updatePitchCurve(const PitchCurveArray& nodes);
    void updateTopoCurve(const TopoCurveArray& values);
    void getSpectrum(float* outBands) const { spectrum_.readBands(outBands); }

    // AI stem separation helpers (MDX-Net runs in Kotlin via ONNX Runtime)
    bool exportMasterForSeparation(const std::string& wavPath, int targetSr, std::string& outError);
    bool loadStemFromWav(const std::string& wavPath, std::string& outError);
    void clearStem();
    bool hasStem() const { return hasStem_.load(); }

    // Real-time lossless 32-bit float WAV recording (lock-free from audio thread)
    bool startLiveRecord(const std::string& wavPath, std::string& outError);
    void stopLiveRecord();
    bool isLiveRecording() const { return recording_.load(); }
    int64_t getLiveRecordFrames() const { return recordedFrames_.load(); }
    int getLiveRecordSampleRate() const { return recordSampleRate_.load(); }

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

    void onErrorAfterClose(oboe::AudioStream* oboeStream, oboe::Result error) override;

private:
    using RB = RubberBand::RubberBandStretcher;
    using SS = signalsmith::stretch::SignalsmithStretch<float>;

    void openStream(int sampleRate);
    void closeStream();
    void triggerFadeIn(int sampleRate);
    void recordWriterLoop(std::string wavPath, int sampleRate);

    int64_t masterToRtFrame(int64_t masterFrame) const;
    int64_t rtToMasterFrame(int64_t rtFrame) const;

    static bool isMultibandActive(const DspParams& p);
    static bool isCurveModeActive(const DspParams& p, const PitchCurveArray& curve, const TopoCurveArray& topo);
    static bool isHpssActive(const DspParams& p);
    static bool isFutureActive(const DspParams& p);
    static bool needsStructuralRebuild(const DspParams& a, const DspParams& b);
    static RB::Options buildRubberBandOptions(const DspParams& p, bool offline);
    static void applyRubberBandFormants(RB& rb, const DspParams& p, double pitchScale);
    static std::unique_ptr<RB> createRubberBand(int sampleRate, const DspParams& p);
    static std::unique_ptr<SS> createSignalsmith(int sampleRate, const DspParams& p);

    std::mutex streamMutex_;
    std::shared_ptr<oboe::AudioStream> stream_;
    std::atomic<bool> closing_{false};
    AudioBufferStereo master_;
    AudioBufferStereo preview_; // <= 48 kHz copy for real-time playback when master_ > 48 kHz
    AudioBufferStereo stemPrimaryMaster_;
    AudioBufferStereo stemPrimaryPreview_;
    std::atomic<bool> hasStem_{false};
    AudioTrackInfo trackInfo_;
    std::atomic<int> masterSampleRate_{0};
    std::atomic<int64_t> totalFrames_{0};
    std::atomic<int> rtSampleRate_{0};
    std::atomic<int64_t> rtTotalFrames_{0};

    std::mutex dspMutex_;
    std::mutex paramMutex_;
    DspParams activeParams_;
    DspParams pendingParams_;
    DspParams lastBuiltParams_;
    bool paramsDirty_ = false;
    PitchCurveArray activeCurve_ = makeDefaultPitchCurve();
    PitchCurveArray pendingCurve_ = makeDefaultPitchCurve();
    bool curveDirty_ = false;
    TopoCurveArray activeTopo_ = makeDefaultTopoCurve();
    TopoCurveArray pendingTopo_ = makeDefaultTopoCurve();
    bool topoDirty_ = false;
    bool lastWarperTopoMode_ = false;
    float lastWarperTopoPhase_ = 0.0f;
    bool lastWarperTopoMobius_ = false;

    // Active stretchers (owned by audio thread while stream is active)
    std::unique_ptr<RB> rb_;
    std::unique_ptr<SS> ss_;
    std::unique_ptr<MultibandPitchShifter> mb_;
    bool mbWasActive_ = false;
    std::unique_ptr<SpectralPitchWarper> warper_;
    bool warperWasActive_ = false;
    std::unique_ptr<FutureReader> future_;
    bool futureWasActive_ = false;
    std::unique_ptr<HpssSeparator> hpss_;
    bool hpssWasActive_ = false;
    bool lastHpssPre_ = true;
    SpectrumAnalyzer spectrum_;
    bool mainEngineWasNeutral_ = true;

    // Off-thread staged & retired stretchers (never allocated/freed on audio thread)
    std::unique_ptr<RB> stagedRb_;
    std::unique_ptr<SS> stagedSs_;
    std::unique_ptr<RB> retiredRb_;
    std::unique_ptr<SS> retiredSs_;
    bool stagedReady_ = false;

    // Real-time smoothed parameters
    float smoothedPitch_ = 0.0f;
    float smoothedTempo_ = 1.0f;
    float smoothedGainDb_ = 0.0f;
    float smoothedFreqShift_ = 0.0f;
    float smoothedDriftDepth_ = 0.0f;
    float smoothedHpss_ = 0.0f;
    float smoothedHpssLow_ = 0.0f;
    float smoothedHpssMid_ = 0.0f;
    float smoothedHpssHigh_ = 0.0f;
    float smoothedCurveDepth_ = 1.0f;
    float smoothedFutureAmt_ = 0.0f;
    float smoothedFutureBright_ = 2400.0f;
    float smoothedStemPrimary_ = 1.0f;
    float smoothedStemResidual_ = 1.0f;
    float prevDriftSt_ = 0.0f;
    float lastAppliedPitch_ = 999.0f;
    float lastAppliedTempo_ = -1.0f;
    float lastAppliedFormant_ = 999.0f;
    bool lastAppliedPreserve_ = false;

    // Short fade-in envelope to prevent clicks on seek/start/bypass/switch
    float fadeGain_ = 0.0f;
    float fadeStep_ = 0.002f;
    std::atomic<bool> pendingFadeIn_{true};
    std::atomic<int64_t> pendingSeek_{-1};

    FrequencyShifter freqShifter_;
    FdnReverb reverb_;
    OrganicPitchDrift drift_;
    PeakLimiter limiter_;
    ContinuousSincResampler tapeSinc_;

    std::atomic<bool> playing_{false};
    std::atomic<double> readPos_{0.0};
    double ssFracAccum_ = 0.0;
    int32_t tailFramesRemaining_ = -1;

    std::atomic<bool> loopEnabled_{false};
    std::atomic<int64_t> loopStart_{0};
    std::atomic<int64_t> loopEnd_{0};

    // Live recording state
    SpscFloatRing recordRing_;
    std::mutex recordMutex_;
    std::thread recordThread_;
    std::atomic<bool> recording_{false};
    std::atomic<bool> recordStopFlag_{false};
    std::atomic<int64_t> recordedFrames_{0};
    std::atomic<int> recordSampleRate_{44100};

    std::atomic<float> exportProgress_{0.0f};
    std::atomic<bool> exportCancel_{false};
    std::atomic<bool> exporting_{false};

    // Pre-allocated scratch buffers for real-time callback (no resize on audio thread)
    std::vector<float> inL_, inR_, outL_, outR_;
};
