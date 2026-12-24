#include "AudioEngine.h"
#include "AudioFileIO.h"
#include "SincResampler.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

using RB = RubberBand::RubberBandStretcher;
using SS = signalsmith::stretch::SignalsmithStretch<float>;

namespace {
constexpr int32_t kSubBlock = 256;
constexpr int32_t kScratchSize = 4096;
constexpr float kSmoothTimeSec = 0.035f;
constexpr float kFadeInTimeSec = 0.015f;

void writeWavFloatHeader(FILE* f, uint32_t sampleRate, uint32_t dataBytes) {
    const uint16_t channels = 2;
    const uint16_t formatTag = 3; // IEEE float
    const uint16_t bps = 32;
    const uint16_t blockAlign = channels * (bps / 8);
    const uint32_t byteRate = sampleRate * blockAlign;
    const uint32_t riffSize = 36u + dataBytes;
    const uint32_t fmtSize = 16u;

    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riffSize, 4, 1, f);
    std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f);
    std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&formatTag, 2, 1, f);
    std::fwrite(&channels, 2, 1, f);
    std::fwrite(&sampleRate, 4, 1, f);
    std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&blockAlign, 2, 1, f);
    std::fwrite(&bps, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&dataBytes, 4, 1, f);
}
} // namespace

// ---------------- MultibandPitchShifter ----------------

void MultibandPitchShifter::prepare(int sampleRate, bool highQuality) {
    sampleRate_ = std::max(8000, sampleRate);
    tonalityLimit_ = std::min(0.45f, 8000.0f / static_cast<float>(sampleRate_));
    crossover_.prepare(sampleRate_, 300.0, 3000.0);

    for (int b = 0; b < 3; ++b) {
        bands_[b] = std::make_unique<SS>();
        if (highQuality) {
            bands_[b]->presetDefault(2, static_cast<float>(sampleRate_));
        } else {
            bands_[b]->presetCheaper(2, static_cast<float>(sampleRate_));
        }
        inL_[b].assign(kMaxBlock, 0.0f);
        inR_[b].assign(kMaxBlock, 0.0f);
        outL_[b].assign(kMaxBlock, 0.0f);
        outR_[b].assign(kMaxBlock, 0.0f);
        smoothedSt_[b] = 0.0f;
        appliedSt_[b] = 999.0f;
    }
}

void MultibandPitchShifter::reset() {
    crossover_.reset();
    for (int b = 0; b < 3; ++b) {
        if (bands_[b]) bands_[b]->reset();
        smoothedSt_[b] = 0.0f;
        appliedSt_[b] = 999.0f;
    }
}

int MultibandPitchShifter::totalLatency() const {
    if (!bands_[0]) return 0;
    return bands_[0]->inputLatency() + bands_[0]->outputLatency();
}

void MultibandPitchShifter::processBlock(
    float* l, float* r, int32_t numFrames,
    float targetLow, float targetMid, float targetHigh,
    bool immediate
) {
    if (!bands_[0] || numFrames <= 0) return;

    const float targets[3] = { targetLow, targetMid, targetHigh };
    int32_t offset = 0;
    while (offset < numFrames) {
        const int32_t n = std::min(kMaxBlock, numFrames - offset);
        const float dtSec = static_cast<float>(n) / static_cast<float>(sampleRate_);
        const float alpha = immediate ? 1.0f : (1.0f - std::exp(-dtSec / kSmoothTimeSec));

        for (int b = 0; b < 3; ++b) {
            smoothedSt_[b] += (targets[b] - smoothedSt_[b]) * alpha;
            if (std::abs(targets[b] - smoothedSt_[b]) < 1e-4f) smoothedSt_[b] = targets[b];
            if (std::abs(smoothedSt_[b] - appliedSt_[b]) > 1e-4f) {
                bands_[b]->setTransposeSemitones(smoothedSt_[b], tonalityLimit_);
                appliedSt_[b] = smoothedSt_[b];
            }
        }

        for (int32_t i = 0; i < n; ++i) {
            crossover_.processStereo(
                l[offset + i], r[offset + i],
                inL_[0][i], inR_[0][i],
                inL_[1][i], inR_[1][i],
                inL_[2][i], inR_[2][i]
            );
        }

        for (int b = 0; b < 3; ++b) {
            float* inPtrs[2] = { inL_[b].data(), inR_[b].data() };
            float* outPtrs[2] = { outL_[b].data(), outR_[b].data() };
            bands_[b]->process(inPtrs, n, outPtrs, n);
        }

        for (int32_t i = 0; i < n; ++i) {
            l[offset + i] = outL_[0][i] + outL_[1][i] + outL_[2][i];
            r[offset + i] = outR_[0][i] + outR_[1][i] + outR_[2][i];
        }

        offset += n;
    }
}

// ---------------- AudioEngine ----------------

AudioEngine::AudioEngine() {
    inL_.resize(kScratchSize, 0.0f);
    inR_.resize(kScratchSize, 0.0f);
    outL_.resize(kScratchSize, 0.0f);
    outR_.resize(kScratchSize, 0.0f);
    ghostEnv_.resize(kSubBlock, 0.0f);
    drift_.reset();
    SincResampler::warmUpRealtimeTable();
}

AudioEngine::~AudioEngine() {
    stopLiveRecord();
    closeStream();
}

void AudioEngine::closeStream() {
    if (stream_) {
        stream_->requestStop();
        stream_->close();
        stream_.reset();
    }
}

void AudioEngine::triggerFadeIn(int sampleRate) {
    fadeGain_ = 0.0f;
    fadeStep_ = 1.0f / std::max(1.0f, kFadeInTimeSec * static_cast<float>(std::max(8000, sampleRate)));
}

void AudioEngine::openStream(int sampleRate) {
    closeStream();
    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Output)
        ->setPerformanceMode(oboe::PerformanceMode::None)
        ->setSharingMode(oboe::SharingMode::Shared)
        ->setFormat(oboe::AudioFormat::Float)
        ->setChannelCount(2)
        ->setSampleRate(sampleRate)
        ->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Best)
        ->setDataCallback(this);

    oboe::Result res = builder.openStream(stream_);
    if (res != oboe::Result::OK) {
        builder.setSampleRate(oboe::kUnspecified);
        res = builder.openStream(stream_);
    }
    if (res == oboe::Result::OK && stream_) {
        int32_t burst = stream_->getFramesPerBurst();
        int32_t cap = stream_->getBufferCapacityInFrames();
        if (burst > 0 && cap > 0) {
            const int32_t streamSr = (stream_->getSampleRate() > 0) ? stream_->getSampleRate() : sampleRate;
            const int32_t targetMs = static_cast<int32_t>((static_cast<int64_t>(streamSr) * 90) / 1000);
            const int32_t target = std::max({burst * 4, targetMs, 2048});
            stream_->setBufferSizeInFrames(std::min(target, cap));
        }
        stream_->requestStart();
    }
}

bool AudioEngine::isMultibandActive(const DspParams& p) {
    return p.pitchModMode == static_cast<int>(PitchModMode::MULTIBAND) &&
           (std::abs(p.bandLowSt) > 0.005f ||
            std::abs(p.bandMidSt) > 0.005f ||
            std::abs(p.bandHighSt) > 0.005f);
}

int64_t AudioEngine::masterToRtFrame(int64_t masterFrame) const {
    const int64_t mt = totalFrames_.load();
    const int64_t rt = rtTotalFrames_.load();
    if (mt <= 0 || rt <= 0) return 0;
    if (mt == rt) return std::clamp<int64_t>(masterFrame, 0, rt - 1);
    const double scaled = static_cast<double>(masterFrame) * static_cast<double>(rt) / static_cast<double>(mt);
    return std::clamp<int64_t>(static_cast<int64_t>(std::llround(scaled)), 0, rt - 1);
}

int64_t AudioEngine::rtToMasterFrame(int64_t rtFrame) const {
    const int64_t mt = totalFrames_.load();
    const int64_t rt = rtTotalFrames_.load();
    if (mt <= 0 || rt <= 0) return 0;
    if (mt == rt) return std::clamp<int64_t>(rtFrame, 0, mt);
    const double scaled = static_cast<double>(rtFrame) * static_cast<double>(mt) / static_cast<double>(rt);
    return std::clamp<int64_t>(static_cast<int64_t>(std::llround(scaled)), 0, mt);
}

bool AudioEngine::isCurveModeActive(const DspParams& p, const PitchCurveArray& curve) {
    return p.pitchModMode == static_cast<int>(PitchModMode::CURVE) &&
           p.curveDepth > 0.005f &&
           SpectralPitchWarper::isCurveActive(curve);
}

bool AudioEngine::isHpssActive(const DspParams& p) {
    return std::abs(p.hpssAmount) > 0.005f;
}

bool AudioEngine::isFutureActive(const DspParams& p) {
    return p.futureMode != static_cast<int>(FutureMode::OFF) && p.futureAmount > 0.005f;
}

bool AudioEngine::isGravityActive(const DspParams& p) {
    return p.gravityAmount > 0.005f;
}

bool AudioEngine::isGhostActive(const DspParams& p) {
    return p.ghostMode != static_cast<int>(GhostMode::OFF) && p.ghostAmount > 0.005f;
}

bool AudioEngine::needsStructuralRebuild(const DspParams& a, const DspParams& b) {
    return a.engine != b.engine ||
           a.window != b.window ||
           a.channelsMode != b.channelsMode ||
           a.signalsmithMode != b.signalsmithMode;
}

RB::Options AudioEngine::buildRubberBandOptions(const DspParams& p, bool offline) {
    RB::Options opts = offline ? RB::OptionProcessOffline : RB::OptionProcessRealTime;
    opts |= RB::OptionEngineFiner;
    opts |= p.preserveFormants ? RB::OptionFormantPreserved : RB::OptionFormantShifted;

    switch (p.window) {
        case 1: opts |= RB::OptionWindowShort; break;
        case 2: opts |= RB::OptionWindowLong; break;
        default: opts |= RB::OptionWindowStandard; break;
    }
    opts |= (p.channelsMode == 1) ? RB::OptionChannelsApart : RB::OptionChannelsTogether;
    opts |= offline ? RB::OptionPitchHighQuality : RB::OptionPitchHighConsistency;
    return opts;
}

std::unique_ptr<RB> AudioEngine::createRubberBand(int sampleRate, const DspParams& p) {
    int sr = std::max(8000, sampleRate);
    auto rb = std::make_unique<RB>(sr, 2, buildRubberBandOptions(p, false));
    rb->setMaxProcessSize(1024);
    rb->setTimeRatio(1.0 / std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0));
    rb->setPitchScale(std::pow(2.0, static_cast<double>(p.pitchSemitones) / 12.0));
    rb->setFormantScale(std::pow(2.0, static_cast<double>(p.formantSemitones) / 12.0));
    return rb;
}

std::unique_ptr<SS> AudioEngine::createSignalsmith(int sampleRate, const DspParams& p) {
    int sr = std::max(8000, sampleRate);
    auto ss = std::make_unique<SS>();
    if (p.signalsmithMode == 1) {
        ss->configure(2, static_cast<int>(sr * 0.12f), static_cast<int>(sr * 0.015f));
    } else if (p.signalsmithMode == 2) {
        ss->presetCheaper(2, static_cast<float>(sr));
    } else {
        ss->presetDefault(2, static_cast<float>(sr));
    }
    ss->setTransposeSemitones(p.pitchSemitones, std::min(0.45f, 8000.0f / static_cast<float>(sr)));
    ss->setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);
    return ss;
}

bool AudioEngine::loadFile(
    const std::string& path,
    const std::string& extLower,
    const std::string& overrideCodec,
    bool overrideLossy,
    std::string& outError
) {
    exportCancel_.store(true);
    stopLiveRecord();
    playing_.store(false);
    closeStream();

    SincResampler::warmUpRealtimeTable();

    std::lock_guard<std::mutex> lock(dspMutex_);
    preview_.clear();
    bool ok = AudioFileIO::loadAudioFile(path, extLower, master_, trackInfo_, outError);
    if (!ok) {
        masterSampleRate_.store(0);
        totalFrames_.store(0);
        rtSampleRate_.store(0);
        rtTotalFrames_.store(0);
        return false;
    }

    if (!overrideCodec.empty()) {
        trackInfo_.codecName = overrideCodec;
        trackInfo_.isLossy = overrideLossy;
        if (overrideLossy) trackInfo_.bitsPerSample = 0;
    }

    masterSampleRate_.store(master_.sampleRate);
    totalFrames_.store(master_.frames());

    // Build <= 48 kHz preview buffer for smooth real-time playback; master_ stays untouched for export.
    int rtSr = master_.sampleRate;
    int64_t rtTotal = master_.frames();
    if (master_.sampleRate > 48000 && !master_.empty()) {
        const int targetRtSr = (master_.sampleRate % 44100 == 0) ? 44100 : 48000;
        SincResampler::resampleOffline(master_.left, preview_.left, master_.sampleRate, targetRtSr, 32);
        SincResampler::resampleOffline(master_.right, preview_.right, master_.sampleRate, targetRtSr, 32);
        preview_.sampleRate = targetRtSr;
        if (!preview_.empty() && preview_.left.size() == preview_.right.size()) {
            rtSr = preview_.sampleRate;
            rtTotal = preview_.frames();
        } else {
            preview_.clear();
        }
    }
    rtSampleRate_.store(rtSr);
    rtTotalFrames_.store(rtTotal);

    readPos_.store(0.0);
    pendingSeek_.store(-1);
    pendingFadeIn_.store(true);
    ssFracAccum_ = 0.0;
    loopEnabled_.store(false);
    loopStart_.store(0);
    loopEnd_.store(rtTotal);

    {
        std::lock_guard<std::mutex> pl(paramMutex_);
        if (paramsDirty_) {
            activeParams_ = pendingParams_;
            paramsDirty_ = false;
        }
        if (curveDirty_) {
            activeCurve_ = pendingCurve_;
            curveDirty_ = false;
        }
        lastBuiltParams_ = activeParams_;
        stagedRb_.reset();
        stagedSs_.reset();
        retiredRb_.reset();
        retiredSs_.reset();
        stagedReady_ = false;
    }

    smoothedPitch_ = activeParams_.pitchSemitones;
    smoothedTempo_ = activeParams_.tempoRatio;
    smoothedGainDb_ = activeParams_.gainDb;
    smoothedFreqShift_ = activeParams_.freqShiftHz;
    smoothedDriftDepth_ = (activeParams_.pitchModMode == static_cast<int>(PitchModMode::RANDOM))
        ? activeParams_.driftDepth : 0.0f;
    smoothedHpss_ = activeParams_.hpssAmount;
    smoothedCurveDepth_ = activeParams_.curveDepth;
    smoothedFutureAmt_ = activeParams_.futureAmount;
    smoothedGravityAmt_ = activeParams_.gravityAmount;
    smoothedGhostAmt_ = activeParams_.ghostAmount;
    prevDriftSt_ = 0.0f;
    lastAppliedPitch_ = 999.0f;
    lastAppliedTempo_ = -1.0f;
    lastAppliedFormant_ = 999.0f;
    mainEngineWasNeutral_ = true;

    rb_.reset();
    ss_.reset();
    if (activeParams_.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        ss_ = createSignalsmith(rtSr, activeParams_);
    } else if (activeParams_.engine != static_cast<int>(EngineType::TAPE_SINC)) {
        rb_ = createRubberBand(rtSr, activeParams_);
    }

    mb_ = std::make_unique<MultibandPitchShifter>();
    mb_->prepare(rtSr, false);
    mbWasActive_ = false;

    warper_ = std::make_unique<SpectralPitchWarper>();
    warper_->prepare(rtSr, 1024);
    warper_->setTargetCurve(activeCurve_, true);
    warperWasActive_ = false;

    future_ = std::make_unique<FutureReader>();
    future_->prepare(rtSr);
    futureWasActive_ = false;

    gravity_ = std::make_unique<SpectralGravity>();
    gravity_->prepare(rtSr);
    gravityWasActive_ = false;

    hpss_ = std::make_unique<HpssSeparator>();
    hpss_->prepare(rtSr);
    hpssWasActive_ = false;

    ghostDipper_.prepare(rtSr);
    ghostWasActive_ = false;

    spectrum_.prepare(rtSr);

    freqShifter_.prepare(rtSr);
    reverb_.prepare(rtSr);
    drift_.reset();
    limiter_.prepare(rtSr);
    triggerFadeIn(rtSr);
    openStream(rtSr);
    return true;
}

void AudioEngine::setPlaying(bool play) {
    int64_t rtTotal = rtTotalFrames_.load();
    if (rtTotal <= 0) return;
    if (play) {
        if (exporting_.load()) return;
        if (readPos_.load() >= static_cast<double>(std::max<int64_t>(0, rtTotal - 2))) {
            pendingSeek_.store(0);
        }
        pendingFadeIn_.store(true);
    }
    playing_.store(play);
}

void AudioEngine::seekToFrame(int64_t frame) {
    if (rtTotalFrames_.load() <= 0) return;
    int64_t clamped = masterToRtFrame(frame);
    if (playing_.load() || exporting_.load()) {
        pendingSeek_.store(clamped);
    } else {
        std::lock_guard<std::mutex> lock(dspMutex_);
        readPos_.store(static_cast<double>(clamped));
        pendingSeek_.store(-1);
        ssFracAccum_ = 0.0;
        if (rb_) rb_->reset();
        if (ss_) ss_->reset();
        if (mb_) mb_->reset();
        if (warper_) warper_->reset();
        if (future_) future_->reset();
        if (gravity_) gravity_->reset();
        if (hpss_) hpss_->reset();
        ghostDipper_.reset();
        spectrum_.reset();
        freqShifter_.reset();
        reverb_.reset();
        pendingFadeIn_.store(true);
    }
}

void AudioEngine::setLoop(bool enabled, int64_t startFrame, int64_t endFrame) {
    const int64_t mt = totalFrames_.load();
    const int64_t rt = rtTotalFrames_.load();
    if (mt <= 0 || rt <= 0) {
        loopEnabled_.store(false);
        return;
    }
    const int64_t s = masterToRtFrame(startFrame);
    const int64_t rawE = (endFrame >= mt) ? rt : masterToRtFrame(endFrame);
    const int64_t e = std::clamp<int64_t>(rawE, s + 1, std::max<int64_t>(1, rt));
    loopStart_.store(s);
    loopEnd_.store(e);
    loopEnabled_.store(enabled);
}

void AudioEngine::updatePitchCurve(const PitchCurveArray& nodes) {
    std::lock_guard<std::mutex> lock(paramMutex_);
    pendingCurve_ = nodes;
    curveDirty_ = true;
}

void AudioEngine::updateParams(const DspParams& newParams) {
    int sr = rtSampleRate_.load();
    bool needBuild = false;
    std::unique_ptr<RB> oldRb;
    std::unique_ptr<SS> oldSs;

    {
        std::lock_guard<std::mutex> lock(paramMutex_);
        oldRb = std::move(retiredRb_);
        oldSs = std::move(retiredSs_);
        if (sr > 0 && needsStructuralRebuild(newParams, lastBuiltParams_)) {
            needBuild = true;
            lastBuiltParams_ = newParams;
        }
        if (!needBuild) {
            pendingParams_ = newParams;
            paramsDirty_ = true;
        }
    }

    oldRb.reset();
    oldSs.reset();

    if (needBuild) {
        std::unique_ptr<RB> newRb;
        std::unique_ptr<SS> newSs;
        if (newParams.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
            newSs = createSignalsmith(sr, newParams);
        } else if (newParams.engine != static_cast<int>(EngineType::TAPE_SINC)) {
            newRb = createRubberBand(sr, newParams);
        }

        std::lock_guard<std::mutex> lock(paramMutex_);
        oldRb = std::move(retiredRb_);
        oldSs = std::move(retiredSs_);
        std::swap(stagedRb_, newRb);
        std::swap(stagedSs_, newSs);
        stagedReady_ = true;
        pendingParams_ = newParams;
        paramsDirty_ = true;
    }
}

bool AudioEngine::startLiveRecord(const std::string& wavPath, std::string& outError) {
    std::lock_guard<std::mutex> lock(recordMutex_);
    if (recording_.load()) {
        outError = "Запись уже идёт";
        return false;
    }
    int sr = rtSampleRate_.load();
    if (sr <= 0 || rtTotalFrames_.load() <= 0) {
        outError = "Сначала откройте аудиофайл";
        return false;
    }
    if (recordThread_.joinable()) {
        recordStopFlag_.store(true);
        recordThread_.join();
    }

    FILE* test = std::fopen(wavPath.c_str(), "wb");
    if (!test) {
        outError = "Не удалось создать файл записи";
        return false;
    }
    std::fclose(test);

    recordRing_.reset();
    recordedFrames_.store(0);
    recordSampleRate_.store(sr);
    recordStopFlag_.store(false);
    recording_.store(true, std::memory_order_release);

    recordThread_ = std::thread(&AudioEngine::recordWriterLoop, this, wavPath, sr);
    return true;
}

void AudioEngine::stopLiveRecord() {
    std::lock_guard<std::mutex> lock(recordMutex_);
    if (!recording_.load() && !recordThread_.joinable()) return;
    recording_.store(false, std::memory_order_release);
    recordStopFlag_.store(true, std::memory_order_release);
    if (recordThread_.joinable()) {
        recordThread_.join();
    }
}

void AudioEngine::recordWriterLoop(std::string wavPath, int sampleRate) {
    FILE* f = std::fopen(wavPath.c_str(), "wb");
    if (!f) {
        recording_.store(false, std::memory_order_release);
        return;
    }

    writeWavFloatHeader(f, static_cast<uint32_t>(sampleRate), 0u);
    std::vector<float> chunk(8192);
    uint64_t totalFloats = 0;

    while (true) {
        size_t got = recordRing_.pop(chunk.data(), chunk.size());
        if (got > 0) {
            std::fwrite(chunk.data(), sizeof(float), got, f);
            totalFloats += got;
            recordedFrames_.store(static_cast<int64_t>(totalFloats / 2), std::memory_order_relaxed);
        } else {
            if (recordStopFlag_.load(std::memory_order_acquire)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
    }

    uint64_t dataBytes64 = totalFloats * sizeof(float);
    uint32_t dataBytes = (dataBytes64 > 0xFFFFF000ull) ? 0xFFFFF000u : static_cast<uint32_t>(dataBytes64);
    std::fseek(f, 0, SEEK_SET);
    writeWavFloatHeader(f, static_cast<uint32_t>(sampleRate), dataBytes);
    std::fclose(f);
}

std::vector<float> AudioEngine::getWaveformPeaks(int numBins) const {
    std::vector<float> peaks(static_cast<size_t>(std::max(1, numBins)), 0.0f);
    int64_t total = master_.frames();
    if (total <= 0 || numBins <= 0) return peaks;

    double step = static_cast<double>(total) / static_cast<double>(numBins);
    for (int b = 0; b < numBins; ++b) {
        int64_t s = static_cast<int64_t>(b * step);
        int64_t e = std::min<int64_t>(total, static_cast<int64_t>((b + 1) * step));
        int64_t stride = std::max<int64_t>(1, (e - s) / 128);
        float mx = 0.0f;
        for (int64_t i = s; i < e; i += stride) {
            float v = std::max(std::abs(master_.left[static_cast<size_t>(i)]),
                               std::abs(master_.right[static_cast<size_t>(i)]));
            if (v > mx) mx = v;
        }
        peaks[static_cast<size_t>(b)] = mx;
    }
    return peaks;
}

oboe::DataCallbackResult AudioEngine::onAudioReady(
    oboe::AudioStream* /*audioStream*/,
    void* audioData,
    int32_t numFrames
) {
    float* out = static_cast<float*>(audioData);
    std::memset(out, 0, static_cast<size_t>(numFrames * 2) * sizeof(float));

    if (!playing_.load() || master_.empty()) {
        return oboe::DataCallbackResult::Continue;
    }

    std::unique_lock<std::mutex> lock(dspMutex_, std::try_to_lock);
    if (!lock.owns_lock()) {
        return oboe::DataCallbackResult::Continue;
    }

    const AudioBufferStereo& src = preview_.empty() ? master_ : preview_;
    if (src.empty()) {
        return oboe::DataCallbackResult::Continue;
    }
    const int sr = std::max(8000, src.sampleRate);

    if (pendingFadeIn_.exchange(false)) {
        triggerFadeIn(sr);
    }

    bool swappedEngine = false;
    bool bypassChanged = false;
    {
        std::unique_lock<std::mutex> pl(paramMutex_, std::try_to_lock);
        if (pl.owns_lock()) {
            if (stagedReady_ && !retiredRb_ && !retiredSs_) {
                retiredRb_ = std::move(rb_);
                retiredSs_ = std::move(ss_);
                rb_ = std::move(stagedRb_);
                ss_ = std::move(stagedSs_);
                stagedReady_ = false;
                swappedEngine = true;
            }
            if (paramsDirty_) {
                bypassChanged = (pendingParams_.bypass != activeParams_.bypass);
                activeParams_ = pendingParams_;
                paramsDirty_ = false;
            }
            if (curveDirty_) {
                activeCurve_ = pendingCurve_;
                curveDirty_ = false;
                if (warper_) warper_->setTargetCurve(activeCurve_, false);
            }
        }
    }

    if (swappedEngine) {
        ssFracAccum_ = 0.0;
        lastAppliedPitch_ = 999.0f;
        lastAppliedTempo_ = -1.0f;
        lastAppliedFormant_ = 999.0f;
        triggerFadeIn(sr);
    } else if (bypassChanged) {
        triggerFadeIn(sr);
    }

    const bool mbNowActive = !activeParams_.bypass && isMultibandActive(activeParams_);
    if (mbNowActive != mbWasActive_) {
        if (mb_) mb_->reset();
        mbWasActive_ = mbNowActive;
        triggerFadeIn(sr);
    }

    const bool warperNowActive = !activeParams_.bypass && isCurveModeActive(activeParams_, activeCurve_);
    if (warperNowActive != warperWasActive_) {
        if (warper_) {
            warper_->reset();
            warper_->setTargetCurve(activeCurve_, true);
        }
        warperWasActive_ = warperNowActive;
        triggerFadeIn(sr);
    }

    const bool futureNowActive = !activeParams_.bypass && isFutureActive(activeParams_);
    if (futureNowActive != futureWasActive_) {
        if (future_) future_->reset();
        futureWasActive_ = futureNowActive;
        triggerFadeIn(sr);
    }

    const bool gravityNowActive = !activeParams_.bypass && isGravityActive(activeParams_);
    if (gravityNowActive != gravityWasActive_) {
        if (gravity_) gravity_->reset();
        gravityWasActive_ = gravityNowActive;
        triggerFadeIn(sr);
    }

    const bool ghostNowActive = !activeParams_.bypass && isGhostActive(activeParams_);
    if (ghostNowActive != ghostWasActive_) {
        ghostDipper_.reset();
        ghostWasActive_ = ghostNowActive;
    }

    const bool hpssNowActive = !activeParams_.bypass && (isHpssActive(activeParams_) || ghostNowActive);
    if (hpssNowActive != hpssWasActive_) {
        if (hpss_) hpss_->reset();
        hpssWasActive_ = hpssNowActive;
        triggerFadeIn(sr);
    }

    double pos = readPos_.load();
    int64_t seekTarget = pendingSeek_.exchange(-1);
    if (seekTarget >= 0) {
        pos = static_cast<double>(seekTarget);
        ssFracAccum_ = 0.0;
        if (rb_) rb_->reset();
        if (ss_) ss_->reset();
        if (mb_) mb_->reset();
        if (warper_) warper_->reset();
        if (future_) future_->reset();
        if (gravity_) gravity_->reset();
        if (hpss_) hpss_->reset();
        ghostDipper_.reset();
        spectrum_.reset();
        freqShifter_.reset();
        reverb_.reset();
        triggerFadeIn(sr);
    }

    const int64_t total = src.frames();
    const bool loop = loopEnabled_.load();
    const int64_t loopS = loopStart_.load();
    const int64_t loopE = std::min(loopEnd_.load(), total);
    const DspParams& p = activeParams_;

    int32_t offset = 0;
    while (offset < numFrames && playing_.load()) {
        const int32_t block = std::min(kSubBlock, numFrames - offset);
        const float dtSec = static_cast<float>(block) / static_cast<float>(sr);
        const float alpha = 1.0f - std::exp(-dtSec / kSmoothTimeSec);

        const float prevTempo = smoothedTempo_;
        const float prevGainLin = dbToLinear(smoothedGainDb_);
        const float targetDriftDepth = (p.pitchModMode == static_cast<int>(PitchModMode::RANDOM))
            ? p.driftDepth : 0.0f;

        smoothedPitch_ += (p.pitchSemitones - smoothedPitch_) * alpha;
        smoothedTempo_ += (p.tempoRatio - smoothedTempo_) * alpha;
        smoothedGainDb_ += (p.gainDb - smoothedGainDb_) * alpha;
        smoothedFreqShift_ += (p.freqShiftHz - smoothedFreqShift_) * alpha;
        smoothedDriftDepth_ += (targetDriftDepth - smoothedDriftDepth_) * alpha;
        smoothedHpss_ += (p.hpssAmount - smoothedHpss_) * alpha;
        smoothedCurveDepth_ += (p.curveDepth - smoothedCurveDepth_) * alpha;
        smoothedFutureAmt_ += (p.futureAmount - smoothedFutureAmt_) * alpha;
        smoothedGravityAmt_ += (p.gravityAmount - smoothedGravityAmt_) * alpha;
        smoothedGhostAmt_ += (p.ghostAmount - smoothedGhostAmt_) * alpha;

        if (std::abs(p.pitchSemitones - smoothedPitch_) < 1e-4f) smoothedPitch_ = p.pitchSemitones;
        if (std::abs(p.tempoRatio - smoothedTempo_) < 1e-4f) smoothedTempo_ = p.tempoRatio;
        if (std::abs(p.gainDb - smoothedGainDb_) < 1e-4f) smoothedGainDb_ = p.gainDb;
        if (std::abs(p.freqShiftHz - smoothedFreqShift_) < 1e-4f) smoothedFreqShift_ = p.freqShiftHz;
        if (std::abs(targetDriftDepth - smoothedDriftDepth_) < 1e-4f) smoothedDriftDepth_ = targetDriftDepth;
        if (std::abs(p.hpssAmount - smoothedHpss_) < 1e-4f) smoothedHpss_ = p.hpssAmount;
        if (std::abs(p.curveDepth - smoothedCurveDepth_) < 1e-4f) smoothedCurveDepth_ = p.curveDepth;
        if (std::abs(p.futureAmount - smoothedFutureAmt_) < 1e-4f) smoothedFutureAmt_ = p.futureAmount;
        if (std::abs(p.gravityAmount - smoothedGravityAmt_) < 1e-4f) smoothedGravityAmt_ = p.gravityAmount;
        if (std::abs(p.ghostAmount - smoothedGhostAmt_) < 1e-4f) smoothedGhostAmt_ = p.ghostAmount;

        const float driftSt = drift_.advance(dtSec, smoothedDriftDepth_, p.driftSpeed);
        const float effPitch = std::clamp(smoothedPitch_ + driftSt, -26.0f, 26.0f);
        const float nextGainLin = dbToLinear(smoothedGainDb_);

        if (p.bypass) {
            for (int32_t i = 0; i < block; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                if (idx >= total) { playing_.store(false); break; }
                float l = src.left[static_cast<size_t>(idx)];
                float r = src.right[static_cast<size_t>(idx)];
                if (fadeGain_ < 1.0f) {
                    fadeGain_ = std::min(1.0f, fadeGain_ + fadeStep_);
                    l *= fadeGain_;
                    r *= fadeGain_;
                }
                out[(offset + i) * 2] = l;
                out[(offset + i) * 2 + 1] = r;
                pos += 1.0;
            }
            offset += block;
            continue;
        }

        const bool mainEngineNeutral =
            std::abs(effPitch) < 1e-4f &&
            std::abs(smoothedTempo_ - 1.0f) < 1e-4f &&
            std::abs(p.pitchSemitones) < 1e-4f &&
            std::abs(p.tempoRatio - 1.0f) < 1e-4f &&
            std::abs(p.formantSemitones) < 1e-4f &&
            targetDriftDepth < 1e-4f;

        if (mainEngineNeutral != mainEngineWasNeutral_) {
            ssFracAccum_ = 0.0;
            if (rb_) rb_->reset();
            if (ss_) ss_->reset();
            lastAppliedPitch_ = 999.0f;
            lastAppliedTempo_ = -1.0f;
            lastAppliedFormant_ = 999.0f;
            mainEngineWasNeutral_ = mainEngineNeutral;
            triggerFadeIn(sr);
        }

        const float horizonSec = std::clamp(p.futureHorizonMs, 50.0f, 1500.0f) * 0.001f;
        if (mainEngineNeutral) {
            const double startPos = pos;
            for (int32_t i = 0; i < block; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                if (idx < total) {
                    outL_[static_cast<size_t>(i)] = src.left[static_cast<size_t>(idx)];
                    outR_[static_cast<size_t>(i)] = src.right[static_cast<size_t>(idx)];
                    pos += 1.0;
                } else {
                    outL_[static_cast<size_t>(i)] = 0.0f;
                    outR_[static_cast<size_t>(i)] = 0.0f;
                    playing_.store(false);
                }
            }
            if (futureNowActive && future_) {
                future_->processChunk(src, startPos, 1.0, 0.0, loop, loopS, loopE,
                                      outL_.data(), outR_.data(), block,
                                      p.futureMode, smoothedFutureAmt_, horizonSec, 1.0f);
            }
        } else if (p.engine == static_cast<int>(EngineType::TAPE_SINC)) {
            const double startPos = pos;
            const double driftRatio0 = std::pow(2.0, static_cast<double>(prevDriftSt_) / 12.0);
            const double driftRatio1 = std::pow(2.0, static_cast<double>(driftSt) / 12.0);
            const double r0 = std::clamp(static_cast<double>(prevTempo) * driftRatio0, 0.2, 3.5);
            const double r1 = std::clamp(static_cast<double>(smoothedTempo_) * driftRatio1, 0.2, 3.5);
            const double rStep = (r1 - r0) / static_cast<double>(block);
            double rate = r0;
            for (int32_t i = 0; i < block; ++i) {
                if (loop && pos >= static_cast<double>(loopE)) pos = static_cast<double>(loopS);
                if (pos >= static_cast<double>(total - 1)) {
                    for (int32_t z = i; z < block; ++z) {
                        outL_[static_cast<size_t>(z)] = 0.0f;
                        outR_[static_cast<size_t>(z)] = 0.0f;
                    }
                    playing_.store(false);
                    break;
                }
                outL_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(src.left, pos, rate);
                outR_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(src.right, pos, rate);
                pos += rate;
                rate += rStep;
            }
            if (futureNowActive && future_) {
                future_->processChunk(src, startPos, r0, rStep, loop, loopS, loopE,
                                      outL_.data(), outR_.data(), block,
                                      p.futureMode, smoothedFutureAmt_, horizonSec, smoothedTempo_);
            }
        } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH) && ss_) {
            if (std::abs(effPitch - lastAppliedPitch_) > 1e-4f ||
                std::abs(p.formantSemitones - lastAppliedFormant_) > 1e-4f ||
                p.preserveFormants != lastAppliedPreserve_) {
                ss_->setTransposeSemitones(effPitch, std::min(0.45f, 8000.0f / static_cast<float>(sr)));
                ss_->setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);
                lastAppliedPitch_ = effPitch;
                lastAppliedFormant_ = p.formantSemitones;
                lastAppliedPreserve_ = p.preserveFormants;
            }

            const double rate = std::clamp(static_cast<double>(smoothedTempo_), 0.25, 3.0);
            ssFracAccum_ += static_cast<double>(block) * rate;
            int inFrames = std::clamp(static_cast<int>(std::floor(ssFracAccum_)), 0, kScratchSize);
            ssFracAccum_ -= static_cast<double>(inFrames);

            const double ssStartPos = pos;
            for (int i = 0; i < inFrames; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                if (idx < total) {
                    inL_[static_cast<size_t>(i)] = src.left[static_cast<size_t>(idx)];
                    inR_[static_cast<size_t>(i)] = src.right[static_cast<size_t>(idx)];
                    pos += 1.0;
                } else {
                    inL_[static_cast<size_t>(i)] = 0.0f;
                    inR_[static_cast<size_t>(i)] = 0.0f;
                    playing_.store(false);
                }
            }
            if (futureNowActive && future_ && inFrames > 0) {
                future_->processChunk(src, ssStartPos, 1.0, 0.0, loop, loopS, loopE,
                                      inL_.data(), inR_.data(), inFrames,
                                      p.futureMode, smoothedFutureAmt_, horizonSec, smoothedTempo_);
            }
            float* inPtrs[2] = { inL_.data(), inR_.data() };
            float* outPtrs[2] = { outL_.data(), outR_.data() };
            ss_->process(inPtrs, inFrames, outPtrs, block);
        } else if (rb_) {
            if (std::abs(smoothedTempo_ - lastAppliedTempo_) > 1e-4f) {
                rb_->setTimeRatio(1.0 / std::clamp(static_cast<double>(smoothedTempo_), 0.25, 3.0));
                lastAppliedTempo_ = smoothedTempo_;
            }
            if (std::abs(effPitch - lastAppliedPitch_) > 1e-4f) {
                rb_->setPitchScale(std::pow(2.0, static_cast<double>(effPitch) / 12.0));
                lastAppliedPitch_ = effPitch;
            }
            if (std::abs(p.formantSemitones - lastAppliedFormant_) > 1e-4f ||
                p.preserveFormants != lastAppliedPreserve_) {
                rb_->setFormantScale(std::pow(2.0, static_cast<double>(p.formantSemitones) / 12.0));
                rb_->setFormantOption(p.preserveFormants ? RB::OptionFormantPreserved : RB::OptionFormantShifted);
                lastAppliedFormant_ = p.formantSemitones;
                lastAppliedPreserve_ = p.preserveFormants;
            }

            int guard = 0;
            while (rb_->available() < block && guard++ < 32) {
                constexpr int kFeed = 256;
                const double rbStartPos = pos;
                for (int i = 0; i < kFeed; ++i) {
                    int64_t idx = static_cast<int64_t>(pos);
                    if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                    if (idx < total) {
                        inL_[static_cast<size_t>(i)] = src.left[static_cast<size_t>(idx)];
                        inR_[static_cast<size_t>(i)] = src.right[static_cast<size_t>(idx)];
                        pos += 1.0;
                    } else {
                        inL_[static_cast<size_t>(i)] = 0.0f;
                        inR_[static_cast<size_t>(i)] = 0.0f;
                        playing_.store(false);
                    }
                }
                if (futureNowActive && future_) {
                    future_->processChunk(src, rbStartPos, 1.0, 0.0, loop, loopS, loopE,
                                          inL_.data(), inR_.data(), kFeed,
                                          p.futureMode, smoothedFutureAmt_, horizonSec, smoothedTempo_);
                }
                const float* inPtrs[2] = { inL_.data(), inR_.data() };
                rb_->process(inPtrs, kFeed, false);
            }
            float* outPtrs[2] = { outL_.data(), outR_.data() };
            size_t got = rb_->retrieve(outPtrs, static_cast<size_t>(block));
            if (got == 0) {
                triggerFadeIn(sr);
            }
            for (size_t i = got; i < static_cast<size_t>(block); ++i) {
                outL_[i] = 0.0f;
                outR_[i] = 0.0f;
            }
        } else {
            for (int32_t i = 0; i < block; ++i) {
                outL_[static_cast<size_t>(i)] = 0.0f;
                outR_[static_cast<size_t>(i)] = 0.0f;
            }
        }

        // Feed lightweight live spectrum only when Curve editor is active
        if (p.pitchModMode == static_cast<int>(PitchModMode::CURVE)) {
            spectrum_.pushBlock(outL_.data(), outR_.data(), block);
        }

        // Optional 3-band or parametric spectral pitch curve (post main engine)
        if (mbNowActive && mb_) {
            mb_->processBlock(outL_.data(), outR_.data(), block, p.bandLowSt, p.bandMidSt, p.bandHighSt, false);
        } else if (warperNowActive && warper_) {
            warper_->processBlock(outL_.data(), outR_.data(), block, false, smoothedCurveDepth_);
        }

        // Optional Spectral Gravity (crystallization toward dominant peaks)
        if (gravityNowActive && gravity_) {
            gravity_->processBlock(outL_.data(), outR_.data(), block, smoothedGravityAmt_, p.gravityCenters);
        }

        // Optional HPSS percussive / beat balance (+ Ghost envelope extraction)
        const bool emitGhost = ghostNowActive && hpss_ != nullptr;
        if (hpssNowActive && hpss_) {
            const float gMute = (ghostNowActive && p.ghostMuteDrums) ? smoothedGhostAmt_ : 0.0f;
            hpss_->processBlock(
                outL_.data(), outR_.data(), block, smoothedHpss_,
                emitGhost ? ghostEnv_.data() : nullptr, gMute
            );
        }

        const float ceilLin = dbToLinear(p.limiterCeilingDb);
        const float gainStep = (nextGainLin - prevGainLin) / static_cast<float>(block);
        float gain = prevGainLin;
        const float ghostFreqSign = (smoothedFreqShift_ < -1.0f) ? -1.0f : 1.0f;
        for (int32_t i = 0; i < block; ++i) {
            float l = outL_[static_cast<size_t>(i)];
            float r = outR_[static_cast<size_t>(i)];
            float effShift = smoothedFreqShift_;
            float effRoom = p.reverbRoom;
            float effSqueeze = 1.0f;
            if (emitGhost) {
                const float ge = ghostEnv_[static_cast<size_t>(i)];
                if (p.ghostMode == static_cast<int>(GhostMode::PITCH)) {
                    ghostDipper_.processStereo(l, r, ge, smoothedGhostAmt_);
                } else if (p.ghostMode == static_cast<int>(GhostMode::FREQ)) {
                    effShift += ghostFreqSign * ge * smoothedGhostAmt_ * 38.0f;
                } else if (p.ghostMode == static_cast<int>(GhostMode::SQUEEZE)) {
                    effSqueeze = 1.0f - 0.72f * ge * smoothedGhostAmt_;
                    effRoom = std::clamp(p.reverbRoom - 0.35f * ge * smoothedGhostAmt_, 0.1f, 0.98f);
                }
            }
            freqShifter_.processStereo(l, r, effShift);
            reverb_.processStereo(l, r, p.reverbMix, effRoom, p.reverbDamp);
            l *= gain * effSqueeze;
            r *= gain * effSqueeze;
            if (p.limiterEnabled) {
                limiter_.processStereo(l, r, ceilLin);
            }
            if (fadeGain_ < 1.0f) {
                fadeGain_ = std::min(1.0f, fadeGain_ + fadeStep_);
                l *= fadeGain_;
                r *= fadeGain_;
            }
            out[(offset + i) * 2] = l;
            out[(offset + i) * 2 + 1] = r;
            gain += gainStep;
        }

        prevDriftSt_ = driftSt;
        offset += block;
    }

    readPos_.store(pos);

    if (recording_.load(std::memory_order_acquire) && offset > 0) {
        recordRing_.push(out, static_cast<size_t>(offset * 2));
    }

    return oboe::DataCallbackResult::Continue;
}

bool AudioEngine::exportOffline(
    const std::string& outputPath,
    const ExportConfig& config,
    std::string& outError
) {
    stopLiveRecord();
    playing_.store(false);
    exportCancel_.store(false);
    exporting_.store(true);
    struct ExportFlagGuard {
        std::atomic<bool>& flag;
        ~ExportFlagGuard() { flag.store(false); }
    } exportGuard{exporting_};

    std::lock_guard<std::mutex> dspLock(dspMutex_);
    if (master_.empty()) {
        outError = "Аудио не загружено";
        return false;
    }

    exportProgress_.store(0.01f);

    DspParams p;
    PitchCurveArray curve;
    {
        std::lock_guard<std::mutex> lock(paramMutex_);
        p = paramsDirty_ ? pendingParams_ : activeParams_;
        curve = curveDirty_ ? pendingCurve_ : activeCurve_;
    }

    const int sr = master_.sampleRate;
    const int64_t total = master_.frames();
    const double tempo = std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0);
    const double pitchScale = std::pow(2.0, static_cast<double>(p.pitchSemitones) / 12.0);
    const double formantScale = std::pow(2.0, static_cast<double>(p.formantSemitones) / 12.0);
    const bool driftActive = (p.pitchModMode == static_cast<int>(PitchModMode::RANDOM)) && (p.driftDepth > 0.001f);
    const bool mbActive = isMultibandActive(p);
    const bool curveActive = isCurveModeActive(p, curve);
    const bool futureActive = isFutureActive(p);
    const bool gravityActive = isGravityActive(p);
    const bool ghostActive = isGhostActive(p);
    const bool hpssActive = isHpssActive(p) || ghostActive;

    OrganicPitchDrift offDrift;
    offDrift.reset();

    AudioBufferStereo rendered;
    rendered.sampleRate = sr;
    int64_t estOut = static_cast<int64_t>(total / tempo) + sr * 4;
    rendered.left.reserve(static_cast<size_t>(estOut));
    rendered.right.reserve(static_cast<size_t>(estOut));

    constexpr int64_t kBlock = 4096;

    if (p.bypass) {
        rendered.left = master_.left;
        rendered.right = master_.right;
        exportProgress_.store(0.60f);
    } else if (p.engine == static_cast<int>(EngineType::TAPE_SINC)) {
        if (!driftActive) {
            int virtualInRate = static_cast<int>(std::llround(sr * tempo));
            SincResampler::resampleOffline(master_.left, rendered.left, std::max(1000, virtualInRate), sr, 64);
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            exportProgress_.store(0.30f);
            SincResampler::resampleOffline(master_.right, rendered.right, std::max(1000, virtualInRate), sr, 64);
            exportProgress_.store(0.60f);
        } else {
            double pos = 0.0;
            const float dtSec = static_cast<float>(kSubBlock) / static_cast<float>(sr);
            double prevRate = tempo;
            while (pos < static_cast<double>(total - 1)) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                float driftSt = offDrift.advance(dtSec, p.driftDepth, p.driftSpeed);
                double nextRate = std::clamp(tempo * std::pow(2.0, static_cast<double>(driftSt) / 12.0), 0.2, 3.5);
                double rStep = (nextRate - prevRate) / static_cast<double>(kSubBlock);
                double rate = prevRate;
                for (int32_t i = 0; i < kSubBlock && pos < static_cast<double>(total - 1); ++i) {
                    rendered.left.push_back(SincResampler::sampleRealtime(master_.left, pos, rate));
                    rendered.right.push_back(SincResampler::sampleRealtime(master_.right, pos, rate));
                    pos += rate;
                    rate += rStep;
                }
                prevRate = nextRate;
                exportProgress_.store(0.60f * static_cast<float>(pos / std::max<int64_t>(1, total)));
            }
        }
    } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        SS ss;
        if (p.signalsmithMode == 1) {
            ss.configure(2, static_cast<int>(sr * 0.12f), static_cast<int>(sr * 0.015f));
        } else if (p.signalsmithMode == 2) {
            ss.presetCheaper(2, static_cast<float>(sr));
        } else {
            ss.presetDefault(2, static_cast<float>(sr));
        }
        const float tonality = std::min(0.45f, 8000.0f / static_cast<float>(sr));
        ss.setTransposeSemitones(p.pitchSemitones, tonality);
        ss.setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);

        const int64_t stepBlock = driftActive ? kSubBlock : kBlock;
        int64_t pos = 0;
        double accum = 0.0;
        std::vector<float> oL(static_cast<size_t>(stepBlock)), oR(static_cast<size_t>(stepBlock));
        std::vector<float> iL, iR;
        while (pos < total) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            accum += stepBlock * tempo;
            int inCount = static_cast<int>(std::floor(accum));
            accum -= inCount;
            int64_t avail = std::min<int64_t>(inCount, total - pos);
            int outCount = (avail == inCount) ? static_cast<int>(stepBlock)
                : std::max(1, static_cast<int>(std::llround(avail / tempo)));

            if (driftActive) {
                float dtSec = static_cast<float>(outCount) / static_cast<float>(sr);
                float driftSt = offDrift.advance(dtSec, p.driftDepth, p.driftSpeed);
                ss.setTransposeSemitones(std::clamp(p.pitchSemitones + driftSt, -26.0f, 26.0f), tonality);
            }

            iL.resize(static_cast<size_t>(avail));
            iR.resize(static_cast<size_t>(avail));
            if (avail > 0) {
                std::memcpy(iL.data(), master_.left.data() + pos, static_cast<size_t>(avail) * sizeof(float));
                std::memcpy(iR.data(), master_.right.data() + pos, static_cast<size_t>(avail) * sizeof(float));
            }
            float* inPtrs[2] = { iL.data(), iR.data() };
            float* outPtrs[2] = { oL.data(), oR.data() };
            ss.process(inPtrs, static_cast<int>(avail), outPtrs, outCount);

            rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + outCount);
            rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + outCount);
            pos += avail;
            exportProgress_.store(0.60f * (static_cast<float>(pos) / total));
        }
        int lat = ss.outputLatency();
        if (lat > 0) {
            std::vector<float> fL(static_cast<size_t>(lat)), fR(static_cast<size_t>(lat));
            float* outPtrs[2] = { fL.data(), fR.data() };
            ss.flush(outPtrs, lat);
            rendered.left.insert(rendered.left.end(), fL.begin(), fL.end());
            rendered.right.insert(rendered.right.end(), fR.begin(), fR.end());
        }
    } else if (driftActive) {
        // Rubber Band R3 with dynamic pitch drift requires RealTime + HighConsistency mode
        RB rb(sr, 2, buildRubberBandOptions(p, false), 1.0 / tempo, pitchScale);
        rb.setMaxProcessSize(static_cast<size_t>(kSubBlock));
        rb.setFormantScale(formantScale);

        std::vector<float> oL(kSubBlock), oR(kSubBlock);
        for (int64_t pos = 0; pos < total; pos += kSubBlock) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            size_t count = static_cast<size_t>(std::min<int64_t>(kSubBlock, total - pos));
            bool isFinal = (pos + static_cast<int64_t>(count)) >= total;
            float dtOut = static_cast<float>(count) / static_cast<float>(sr * tempo);
            float driftSt = offDrift.advance(dtOut, p.driftDepth, p.driftSpeed);
            double effPitch = std::clamp(static_cast<double>(p.pitchSemitones + driftSt), -26.0, 26.0);
            rb.setPitchScale(std::pow(2.0, effPitch / 12.0));

            const float* inPtrs[2] = { master_.left.data() + pos, master_.right.data() + pos };
            rb.process(inPtrs, count, isFinal);
            while (rb.available() > 0) {
                size_t toRead = std::min<size_t>(kSubBlock, static_cast<size_t>(rb.available()));
                float* outPtrs[2] = { oL.data(), oR.data() };
                size_t got = rb.retrieve(outPtrs, toRead);
                if (got == 0) break;
                rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + got);
                rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + got);
            }
            exportProgress_.store(0.60f * (static_cast<float>(pos + count) / total));
        }
    } else {
        // Exact 2-pass offline Rubber Band R3
        RB rb(sr, 2, buildRubberBandOptions(p, true), 1.0 / tempo, pitchScale);
        rb.setFormantScale(formantScale);
        rb.setExpectedInputDuration(static_cast<size_t>(total));

        for (int64_t pos = 0; pos < total; pos += kBlock) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            size_t count = static_cast<size_t>(std::min<int64_t>(kBlock, total - pos));
            const float* inPtrs[2] = { master_.left.data() + pos, master_.right.data() + pos };
            rb.study(inPtrs, count, (pos + static_cast<int64_t>(count)) >= total);
            exportProgress_.store(0.22f * (static_cast<float>(pos + count) / total));
        }

        std::vector<float> oL(kBlock), oR(kBlock);
        for (int64_t pos = 0; pos < total; pos += kBlock) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            size_t count = static_cast<size_t>(std::min<int64_t>(kBlock, total - pos));
            const float* inPtrs[2] = { master_.left.data() + pos, master_.right.data() + pos };
            rb.process(inPtrs, count, (pos + static_cast<int64_t>(count)) >= total);
            while (rb.available() > 0) {
                size_t toRead = std::min<size_t>(kBlock, static_cast<size_t>(rb.available()));
                float* outPtrs[2] = { oL.data(), oR.data() };
                size_t got = rb.retrieve(outPtrs, toRead);
                if (got == 0) break;
                rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + got);
                rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + got);
            }
            exportProgress_.store(0.22f + 0.38f * (static_cast<float>(pos + count) / total));
        }
    }

    if (exportCancel_.load()) { outError = "Отменено"; return false; }

    // Apply post-FX (future reader, pitch mod, gravity, HPSS/ghost, freq shift, reverb, gain)
    if (!p.bypass) {
        if (futureActive && !rendered.empty()) {
            FutureReader fut;
            fut.prepare(sr);
            const float horizonSec = std::clamp(p.futureHorizonMs, 50.0f, 1500.0f) * 0.001f;
            const int64_t n = rendered.frames();
            for (int64_t i = 0; i < n; i += kSubBlock) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                const int32_t count = static_cast<int32_t>(std::min<int64_t>(kSubBlock, n - i));
                fut.processChunk(
                    rendered, static_cast<double>(i), 1.0, 0.0, false, 0, n,
                    rendered.left.data() + i, rendered.right.data() + i, count,
                    p.futureMode, p.futureAmount, horizonSec, 1.0f
                );
            }
        }

        if (mbActive && !rendered.empty()) {
            MultibandPitchShifter mb;
            mb.prepare(sr, true); // high quality presetDefault for offline
            size_t lat = static_cast<size_t>(std::max(0, mb.totalLatency()));
            if (lat > 0) {
                rendered.left.insert(rendered.left.end(), lat, 0.0f);
                rendered.right.insert(rendered.right.end(), lat, 0.0f);
            }
            int64_t n = rendered.frames();
            for (int64_t i = 0; i < n; i += kSubBlock) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                int32_t count = static_cast<int32_t>(std::min<int64_t>(kSubBlock, n - i));
                mb.processBlock(
                    rendered.left.data() + i, rendered.right.data() + i, count,
                    p.bandLowSt, p.bandMidSt, p.bandHighSt, true
                );
                exportProgress_.store(0.60f + 0.08f * (static_cast<float>(i + count) / std::max<int64_t>(1, n)));
            }
            if (lat > 0 && rendered.left.size() > lat) {
                rendered.left.erase(rendered.left.begin(), rendered.left.begin() + static_cast<ptrdiff_t>(lat));
                rendered.right.erase(rendered.right.begin(), rendered.right.begin() + static_cast<ptrdiff_t>(lat));
            }
        } else if (curveActive && !rendered.empty()) {
            SpectralPitchWarper warper;
            warper.prepare(sr, 512); // 87.5% overlap for offline quality
            warper.setTargetCurve(curve, true);
            size_t lat = static_cast<size_t>(std::max(0, warper.totalLatency()));
            if (lat > 0) {
                rendered.left.insert(rendered.left.end(), lat, 0.0f);
                rendered.right.insert(rendered.right.end(), lat, 0.0f);
            }
            int64_t n = rendered.frames();
            for (int64_t i = 0; i < n; i += kSubBlock) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                int32_t count = static_cast<int32_t>(std::min<int64_t>(kSubBlock, n - i));
                warper.processBlock(rendered.left.data() + i, rendered.right.data() + i, count, true, p.curveDepth);
                exportProgress_.store(0.60f + 0.08f * (static_cast<float>(i + count) / std::max<int64_t>(1, n)));
            }
            if (lat > 0 && rendered.left.size() > lat) {
                rendered.left.erase(rendered.left.begin(), rendered.left.begin() + static_cast<ptrdiff_t>(lat));
                rendered.right.erase(rendered.right.begin(), rendered.right.begin() + static_cast<ptrdiff_t>(lat));
            }
        }

        if (gravityActive && !rendered.empty()) {
            SpectralGravity grav;
            grav.prepare(sr);
            const size_t lat = static_cast<size_t>(std::max(0, grav.totalLatency()));
            if (lat > 0) {
                rendered.left.insert(rendered.left.end(), lat, 0.0f);
                rendered.right.insert(rendered.right.end(), lat, 0.0f);
            }
            const int64_t n = rendered.frames();
            for (int64_t i = 0; i < n; i += kSubBlock) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                const int32_t count = static_cast<int32_t>(std::min<int64_t>(kSubBlock, n - i));
                grav.processBlock(rendered.left.data() + i, rendered.right.data() + i, count, p.gravityAmount, p.gravityCenters);
            }
            if (lat > 0 && rendered.left.size() > lat) {
                rendered.left.erase(rendered.left.begin(), rendered.left.begin() + static_cast<ptrdiff_t>(lat));
                rendered.right.erase(rendered.right.begin(), rendered.right.begin() + static_cast<ptrdiff_t>(lat));
            }
        }

        constexpr int64_t kGhostDecim = 16;
        std::vector<float> offGhostEnv;
        const int64_t preTailFrames = rendered.frames();
        if (hpssActive && !rendered.empty()) {
            HpssSeparator hpss;
            hpss.prepare(sr);
            const size_t lat = static_cast<size_t>(std::max(0, hpss.totalLatency()));
            if (lat > 0) {
                rendered.left.insert(rendered.left.end(), lat, 0.0f);
                rendered.right.insert(rendered.right.end(), lat, 0.0f);
            }
            if (ghostActive) {
                offGhostEnv.assign(static_cast<size_t>((preTailFrames + kGhostDecim - 1) / kGhostDecim + 1), 0.0f);
            }
            std::vector<float> tmpGhost(static_cast<size_t>(kSubBlock), 0.0f);
            const float gMute = (ghostActive && p.ghostMuteDrums) ? p.ghostAmount : 0.0f;
            const int64_t n = rendered.frames();
            for (int64_t i = 0; i < n; i += kSubBlock) {
                if (exportCancel_.load()) { outError = "Отменено"; return false; }
                const int32_t count = static_cast<int32_t>(std::min<int64_t>(kSubBlock, n - i));
                hpss.processBlock(
                    rendered.left.data() + i, rendered.right.data() + i, count, p.hpssAmount,
                    ghostActive ? tmpGhost.data() : nullptr, gMute
                );
                if (ghostActive) {
                    for (int32_t k = 0; k < count; ++k) {
                        int64_t aligned = (i + k) - static_cast<int64_t>(lat);
                        if (aligned >= 0 && aligned < preTailFrames && (aligned % kGhostDecim == 0)) {
                            offGhostEnv[static_cast<size_t>(aligned / kGhostDecim)] = tmpGhost[static_cast<size_t>(k)];
                        }
                    }
                }
                exportProgress_.store(0.68f + 0.05f * (static_cast<float>(i + count) / std::max<int64_t>(1, n)));
            }
            if (lat > 0 && rendered.left.size() > lat) {
                rendered.left.erase(rendered.left.begin(), rendered.left.begin() + static_cast<ptrdiff_t>(lat));
                rendered.right.erase(rendered.right.begin(), rendered.right.begin() + static_cast<ptrdiff_t>(lat));
            }
        }

        if (p.reverbMix > 0.01f) {
            float tailSec = 1.0f + p.reverbRoom * 3.5f;
            size_t tailFrames = static_cast<size_t>(tailSec * static_cast<float>(sr));
            rendered.left.insert(rendered.left.end(), tailFrames, 0.0f);
            rendered.right.insert(rendered.right.end(), tailFrames, 0.0f);
        }

        FrequencyShifter fs;
        fs.prepare(sr);
        FdnReverb rev;
        rev.prepare(sr);
        GhostPitchDipper offDipper;
        if (ghostActive && p.ghostMode == static_cast<int>(GhostMode::PITCH)) {
            offDipper.prepare(sr);
        }

        float gain = dbToLinear(p.gainDb);
        const float ghostFreqSign = (p.freqShiftHz < -1.0f) ? -1.0f : 1.0f;
        const bool hasGhostEnv = ghostActive && !offGhostEnv.empty();
        const int64_t n = rendered.frames();
        for (int64_t i = 0; i < n; ++i) {
            float l = rendered.left[static_cast<size_t>(i)];
            float r = rendered.right[static_cast<size_t>(i)];
            float effShift = p.freqShiftHz;
            float effRoom = p.reverbRoom;
            float effSqueeze = 1.0f;
            if (hasGhostEnv && i < preTailFrames) {
                const size_t gi = static_cast<size_t>(i / kGhostDecim);
                const float gf = static_cast<float>(i % kGhostDecim) / static_cast<float>(kGhostDecim);
                const float ge = offGhostEnv[gi] + (offGhostEnv[std::min(gi + 1, offGhostEnv.size() - 1)] - offGhostEnv[gi]) * gf;
                if (p.ghostMode == static_cast<int>(GhostMode::PITCH)) {
                    offDipper.processStereo(l, r, ge, p.ghostAmount);
                } else if (p.ghostMode == static_cast<int>(GhostMode::FREQ)) {
                    effShift += ghostFreqSign * ge * p.ghostAmount * 38.0f;
                } else if (p.ghostMode == static_cast<int>(GhostMode::SQUEEZE)) {
                    effSqueeze = 1.0f - 0.72f * ge * p.ghostAmount;
                    effRoom = std::clamp(p.reverbRoom - 0.35f * ge * p.ghostAmount, 0.1f, 0.98f);
                }
            }
            fs.processStereo(l, r, effShift);
            rev.processStereo(l, r, p.reverbMix, effRoom, p.reverbDamp);
            rendered.left[static_cast<size_t>(i)] = l * gain * effSqueeze;
            rendered.right[static_cast<size_t>(i)] = r * gain * effSqueeze;
        }
    }

    int outSr = (config.targetSampleRate > 0) ? config.targetSampleRate : sr;
    if (outSr != sr) {
        std::vector<float> rsL, rsR;
        SincResampler::resampleOffline(rendered.left, rsL, sr, outSr, 64);
        SincResampler::resampleOffline(rendered.right, rsR, sr, outSr, 64);
        rendered.left = std::move(rsL);
        rendered.right = std::move(rsR);
        rendered.sampleRate = outSr;
    }
    exportProgress_.store(0.75f);

    float ceilLin = dbToLinear(config.ceilingDb);
    if (config.normalize && !rendered.empty()) {
        float peak = 0.0f;
        for (size_t i = 0; i < rendered.left.size(); ++i) {
            peak = std::max(peak, std::max(std::abs(rendered.left[i]), std::abs(rendered.right[i])));
        }
        if (peak > 1e-6f) {
            float scale = ceilLin / peak;
            for (size_t i = 0; i < rendered.left.size(); ++i) {
                rendered.left[i] *= scale;
                rendered.right[i] *= scale;
            }
        }
    }

    if (p.limiterEnabled || config.container != ExportContainer::WAV_32F) {
        PeakLimiter lim;
        lim.prepare(outSr);
        for (size_t i = 0; i < rendered.left.size(); ++i) {
            lim.processStereo(rendered.left[i], rendered.right[i], ceilLin);
        }
    }
    exportProgress_.store(0.80f);

    bool ok = false;
    switch (config.container) {
        case ExportContainer::WAV_16:
            ok = AudioFileIO::writeWavFile(outputPath, rendered, outSr, 16, false, config.dither, outError);
            break;
        case ExportContainer::WAV_24:
            ok = AudioFileIO::writeWavFile(outputPath, rendered, outSr, 24, false, config.dither, outError);
            break;
        case ExportContainer::WAV_32F:
            ok = AudioFileIO::writeWavFile(outputPath, rendered, outSr, 32, true, DitherMode::NONE, outError);
            break;
        case ExportContainer::FLAC_16:
            ok = AudioFileIO::writeFlacFile(outputPath, rendered, outSr, 16, config.flacCompression, config.dither, exportProgress_, outError);
            break;
        case ExportContainer::FLAC_24:
            ok = AudioFileIO::writeFlacFile(outputPath, rendered, outSr, 24, config.flacCompression, config.dither, exportProgress_, outError);
            break;
    }

    if (ok) exportProgress_.store(1.0f);
    return ok;
}
