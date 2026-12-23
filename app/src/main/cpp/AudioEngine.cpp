#include "AudioEngine.h"
#include "AudioFileIO.h"
#include "SincResampler.h"

#include <algorithm>
#include <cmath>
#include <cstring>

using RB = RubberBand::RubberBandStretcher;
using SS = signalsmith::stretch::SignalsmithStretch<float>;

namespace {
constexpr int32_t kSubBlock = 256;
constexpr int32_t kScratchSize = 4096;
constexpr float kSmoothTimeSec = 0.035f;
constexpr float kFadeInTimeSec = 0.015f;
} // namespace

AudioEngine::AudioEngine() {
    inL_.resize(kScratchSize, 0.0f);
    inR_.resize(kScratchSize, 0.0f);
    outL_.resize(kScratchSize, 0.0f);
    outR_.resize(kScratchSize, 0.0f);
    SincResampler::warmUpRealtimeTable();
}

AudioEngine::~AudioEngine() {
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
            int32_t target = std::max(burst * 8, 2048);
            stream_->setBufferSizeInFrames(std::min(target, cap));
        }
        stream_->requestStart();
    }
}

bool AudioEngine::needsStructuralRebuild(const DspParams& a, const DspParams& b) {
    return a.engine != b.engine ||
           a.window != b.window ||
           a.channelsMode != b.channelsMode ||
           a.signalsmithMode != b.signalsmithMode ||
           a.transients != b.transients ||
           a.phase != b.phase ||
           a.detector != b.detector;
}

RB::Options AudioEngine::buildRubberBandOptions(const DspParams& p, bool offline) {
    RB::Options opts = offline ? RB::OptionProcessOffline : RB::OptionProcessRealTime;
    opts |= (p.engine == static_cast<int>(EngineType::RUBBERBAND_R3))
        ? RB::OptionEngineFiner
        : RB::OptionEngineFaster;

    opts |= p.preserveFormants ? RB::OptionFormantPreserved : RB::OptionFormantShifted;

    switch (p.transients) {
        case 1: opts |= RB::OptionTransientsMixed; break;
        case 2: opts |= RB::OptionTransientsSmooth; break;
        default: opts |= RB::OptionTransientsCrisp; break;
    }
    opts |= (p.phase == 1) ? RB::OptionPhaseIndependent : RB::OptionPhaseLaminar;
    switch (p.window) {
        case 1: opts |= RB::OptionWindowShort; break;
        case 2: opts |= RB::OptionWindowLong; break;
        default: opts |= RB::OptionWindowStandard; break;
    }
    opts |= (p.channelsMode == 1) ? RB::OptionChannelsApart : RB::OptionChannelsTogether;
    switch (p.detector) {
        case 1: opts |= RB::OptionDetectorPercussive; break;
        case 2: opts |= RB::OptionDetectorSoft; break;
        default: opts |= RB::OptionDetectorCompound; break;
    }
    // HighConsistency prevents clicks/glitches during live pitch slider drags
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
    ss->setTransposeSemitones(p.pitchSemitones, std::min(0.45f, 8000.0f / sr));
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
    playing_.store(false);
    closeStream();

    SincResampler::warmUpRealtimeTable();

    std::lock_guard<std::mutex> lock(dspMutex_);
    bool ok = AudioFileIO::loadAudioFile(path, extLower, master_, trackInfo_, outError);
    if (!ok) {
        masterSampleRate_.store(0);
        totalFrames_.store(0);
        return false;
    }

    if (!overrideCodec.empty()) {
        trackInfo_.codecName = overrideCodec;
        trackInfo_.isLossy = overrideLossy;
        if (overrideLossy) trackInfo_.bitsPerSample = 0;
    }

    masterSampleRate_.store(master_.sampleRate);
    totalFrames_.store(master_.frames());

    readPos_.store(0.0);
    pendingSeek_.store(-1);
    pendingFadeIn_.store(true);
    ssFracAccum_ = 0.0;
    loopEnabled_.store(false);
    loopStart_.store(0);
    loopEnd_.store(master_.frames());

    {
        std::lock_guard<std::mutex> pl(paramMutex_);
        if (paramsDirty_) {
            activeParams_ = pendingParams_;
            paramsDirty_ = false;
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
    lastAppliedPitch_ = 999.0f;
    lastAppliedTempo_ = -1.0f;
    lastAppliedFormant_ = 999.0f;

    rb_.reset();
    ss_.reset();
    if (activeParams_.engine == static_cast<int>(EngineType::RUBBERBAND_R3) ||
        activeParams_.engine == static_cast<int>(EngineType::RUBBERBAND_R2)) {
        rb_ = createRubberBand(master_.sampleRate, activeParams_);
    } else if (activeParams_.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        ss_ = createSignalsmith(master_.sampleRate, activeParams_);
    }

    reverb_.prepare(master_.sampleRate);
    limiter_.prepare(master_.sampleRate);
    triggerFadeIn(master_.sampleRate);
    openStream(master_.sampleRate);
    return true;
}

void AudioEngine::setPlaying(bool play) {
    if (totalFrames_.load() <= 0) return;
    if (play) {
        pendingFadeIn_.store(true);
    }
    playing_.store(play);
}

void AudioEngine::seekToFrame(int64_t frame) {
    int64_t total = totalFrames_.load();
    if (total <= 0) return;
    int64_t clamped = std::clamp<int64_t>(frame, 0, total - 1);
    if (playing_.load()) {
        pendingSeek_.store(clamped);
    } else {
        std::lock_guard<std::mutex> lock(dspMutex_);
        readPos_.store(static_cast<double>(clamped));
        pendingSeek_.store(-1);
        ssFracAccum_ = 0.0;
        if (rb_) rb_->reset();
        if (ss_) ss_->reset();
        pendingFadeIn_.store(true);
    }
}

void AudioEngine::setLoop(bool enabled, int64_t startFrame, int64_t endFrame) {
    int64_t total = totalFrames_.load();
    int64_t s = std::clamp<int64_t>(startFrame, 0, std::max<int64_t>(0, total - 1));
    int64_t e = std::clamp<int64_t>(endFrame, s + 1, std::max<int64_t>(1, total));
    loopStart_.store(s);
    loopEnd_.store(e);
    loopEnabled_.store(enabled);
}

void AudioEngine::updateParams(const DspParams& newParams) {
    int sr = masterSampleRate_.load();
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

    // Destroy retired stretchers outside the mutex
    oldRb.reset();
    oldSs.reset();

    if (needBuild) {
        std::unique_ptr<RB> newRb;
        std::unique_ptr<SS> newSs;
        if (newParams.engine == static_cast<int>(EngineType::RUBBERBAND_R3) ||
            newParams.engine == static_cast<int>(EngineType::RUBBERBAND_R2)) {
            newRb = createRubberBand(sr, newParams);
        } else if (newParams.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
            newSs = createSignalsmith(sr, newParams);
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

    const int sr = std::max(8000, master_.sampleRate);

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

    double pos = readPos_.load();
    int64_t seekTarget = pendingSeek_.exchange(-1);
    if (seekTarget >= 0) {
        pos = static_cast<double>(seekTarget);
        ssFracAccum_ = 0.0;
        if (rb_) rb_->reset();
        if (ss_) ss_->reset();
        triggerFadeIn(sr);
    }

    const int64_t total = master_.frames();
    const bool loop = loopEnabled_.load();
    const int64_t loopS = loopStart_.load();
    const int64_t loopE = std::min(loopEnd_.load(), total);
    const DspParams& p = activeParams_;

    int32_t offset = 0;
    while (offset < numFrames && playing_.load()) {
        const int32_t block = std::min(kSubBlock, numFrames - offset);
        const float alpha = 1.0f - std::exp(-static_cast<float>(block) / (kSmoothTimeSec * static_cast<float>(sr)));

        const float prevTempo = smoothedTempo_;
        const float prevGainLin = dbToLinear(smoothedGainDb_);

        smoothedPitch_ += (p.pitchSemitones - smoothedPitch_) * alpha;
        smoothedTempo_ += (p.tempoRatio - smoothedTempo_) * alpha;
        smoothedGainDb_ += (p.gainDb - smoothedGainDb_) * alpha;

        if (std::abs(p.pitchSemitones - smoothedPitch_) < 1e-4f) smoothedPitch_ = p.pitchSemitones;
        if (std::abs(p.tempoRatio - smoothedTempo_) < 1e-4f) smoothedTempo_ = p.tempoRatio;
        if (std::abs(p.gainDb - smoothedGainDb_) < 1e-4f) smoothedGainDb_ = p.gainDb;

        const float nextGainLin = dbToLinear(smoothedGainDb_);

        if (p.bypass) {
            for (int32_t i = 0; i < block; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                if (idx >= total) { playing_.store(false); break; }
                float l = master_.left[static_cast<size_t>(idx)];
                float r = master_.right[static_cast<size_t>(idx)];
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

        if (p.engine == static_cast<int>(EngineType::TAPE_SINC)) {
            const double r0 = std::clamp(static_cast<double>(prevTempo), 0.25, 3.0);
            const double r1 = std::clamp(static_cast<double>(smoothedTempo_), 0.25, 3.0);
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
                outL_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(master_.left, pos, rate);
                outR_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(master_.right, pos, rate);
                pos += rate;
                rate += rStep;
            }
        } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH) && ss_) {
            if (std::abs(smoothedPitch_ - lastAppliedPitch_) > 1e-4f ||
                std::abs(p.formantSemitones - lastAppliedFormant_) > 1e-4f ||
                p.preserveFormants != lastAppliedPreserve_) {
                ss_->setTransposeSemitones(smoothedPitch_, std::min(0.45f, 8000.0f / static_cast<float>(sr)));
                ss_->setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);
                lastAppliedPitch_ = smoothedPitch_;
                lastAppliedFormant_ = p.formantSemitones;
                lastAppliedPreserve_ = p.preserveFormants;
            }

            const double rate = std::clamp(static_cast<double>(smoothedTempo_), 0.25, 3.0);
            ssFracAccum_ += static_cast<double>(block) * rate;
            int inFrames = std::clamp(static_cast<int>(std::floor(ssFracAccum_)), 0, kScratchSize);
            ssFracAccum_ -= static_cast<double>(inFrames);

            for (int i = 0; i < inFrames; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                if (idx < total) {
                    inL_[static_cast<size_t>(i)] = master_.left[static_cast<size_t>(idx)];
                    inR_[static_cast<size_t>(i)] = master_.right[static_cast<size_t>(idx)];
                    pos += 1.0;
                } else {
                    inL_[static_cast<size_t>(i)] = 0.0f;
                    inR_[static_cast<size_t>(i)] = 0.0f;
                    playing_.store(false);
                }
            }
            float* inPtrs[2] = { inL_.data(), inR_.data() };
            float* outPtrs[2] = { outL_.data(), outR_.data() };
            ss_->process(inPtrs, inFrames, outPtrs, block);
        } else if (rb_) {
            if (std::abs(smoothedTempo_ - lastAppliedTempo_) > 1e-4f) {
                rb_->setTimeRatio(1.0 / std::clamp(static_cast<double>(smoothedTempo_), 0.25, 3.0));
                lastAppliedTempo_ = smoothedTempo_;
            }
            if (std::abs(smoothedPitch_ - lastAppliedPitch_) > 1e-4f) {
                rb_->setPitchScale(std::pow(2.0, static_cast<double>(smoothedPitch_) / 12.0));
                lastAppliedPitch_ = smoothedPitch_;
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
                for (int i = 0; i < kFeed; ++i) {
                    int64_t idx = static_cast<int64_t>(pos);
                    if (loop && idx >= loopE) { pos = static_cast<double>(loopS); idx = loopS; }
                    if (idx < total) {
                        inL_[static_cast<size_t>(i)] = master_.left[static_cast<size_t>(idx)];
                        inR_[static_cast<size_t>(i)] = master_.right[static_cast<size_t>(idx)];
                        pos += 1.0;
                    } else {
                        inL_[static_cast<size_t>(i)] = 0.0f;
                        inR_[static_cast<size_t>(i)] = 0.0f;
                        playing_.store(false);
                    }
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

        const float ceilLin = dbToLinear(p.limiterCeilingDb);
        const float gainStep = (nextGainLin - prevGainLin) / static_cast<float>(block);
        float gain = prevGainLin;
        for (int32_t i = 0; i < block; ++i) {
            float l = outL_[static_cast<size_t>(i)];
            float r = outR_[static_cast<size_t>(i)];
            reverb_.processStereo(l, r, p.reverbMix, p.reverbRoom, p.reverbDamp);
            l *= gain;
            r *= gain;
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

        offset += block;
    }

    readPos_.store(pos);
    return oboe::DataCallbackResult::Continue;
}

bool AudioEngine::exportOffline(
    const std::string& outputPath,
    const ExportConfig& config,
    std::string& outError
) {
    if (master_.empty()) {
        outError = "Аудио не загружено";
        return false;
    }

    playing_.store(false);
    exportCancel_.store(false);
    exportProgress_.store(0.01f);

    DspParams p;
    {
        std::lock_guard<std::mutex> lock(paramMutex_);
        p = paramsDirty_ ? pendingParams_ : activeParams_;
    }

    const int sr = master_.sampleRate;
    const int64_t total = master_.frames();
    const double tempo = std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0);
    const double pitchScale = std::pow(2.0, static_cast<double>(p.pitchSemitones) / 12.0);
    const double formantScale = std::pow(2.0, static_cast<double>(p.formantSemitones) / 12.0);

    AudioBufferStereo rendered;
    rendered.sampleRate = sr;
    int64_t estOut = static_cast<int64_t>(total / tempo) + sr;
    rendered.left.reserve(static_cast<size_t>(estOut));
    rendered.right.reserve(static_cast<size_t>(estOut));

    constexpr int64_t kBlock = 4096;

    if (p.bypass) {
        rendered.left = master_.left;
        rendered.right = master_.right;
        exportProgress_.store(0.65f);
    } else if (p.engine == static_cast<int>(EngineType::TAPE_SINC)) {
        int virtualInRate = static_cast<int>(std::llround(sr * tempo));
        SincResampler::resampleOffline(master_.left, rendered.left, std::max(1000, virtualInRate), sr, 64);
        if (exportCancel_.load()) { outError = "Отменено"; return false; }
        exportProgress_.store(0.35f);
        SincResampler::resampleOffline(master_.right, rendered.right, std::max(1000, virtualInRate), sr, 64);
        exportProgress_.store(0.65f);
    } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        SS ss;
        if (p.signalsmithMode == 1) {
            ss.configure(2, static_cast<int>(sr * 0.12f), static_cast<int>(sr * 0.015f));
        } else if (p.signalsmithMode == 2) {
            ss.presetCheaper(2, static_cast<float>(sr));
        } else {
            ss.presetDefault(2, static_cast<float>(sr));
        }
        ss.setTransposeSemitones(p.pitchSemitones, std::min(0.45f, 8000.0f / static_cast<float>(sr)));
        ss.setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);

        int64_t pos = 0;
        double accum = 0.0;
        std::vector<float> oL(kBlock), oR(kBlock);
        while (pos < total) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            accum += kBlock * tempo;
            int inCount = static_cast<int>(std::floor(accum));
            accum -= inCount;
            int64_t avail = std::min<int64_t>(inCount, total - pos);
            int outCount = (avail == inCount) ? static_cast<int>(kBlock)
                : std::max(1, static_cast<int>(std::llround(avail / tempo)));

            std::vector<float> iL(static_cast<size_t>(avail)), iR(static_cast<size_t>(avail));
            std::memcpy(iL.data(), master_.left.data() + pos, static_cast<size_t>(avail) * sizeof(float));
            std::memcpy(iR.data(), master_.right.data() + pos, static_cast<size_t>(avail) * sizeof(float));
            float* inPtrs[2] = { iL.data(), iR.data() };
            float* outPtrs[2] = { oL.data(), oR.data() };
            ss.process(inPtrs, static_cast<int>(avail), outPtrs, outCount);

            rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + outCount);
            rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + outCount);
            pos += avail;
            exportProgress_.store(0.65f * (static_cast<float>(pos) / total));
        }
        int lat = ss.outputLatency();
        if (lat > 0) {
            std::vector<float> fL(static_cast<size_t>(lat)), fR(static_cast<size_t>(lat));
            float* outPtrs[2] = { fL.data(), fR.data() };
            ss.flush(outPtrs, lat);
            rendered.left.insert(rendered.left.end(), fL.begin(), fL.end());
            rendered.right.insert(rendered.right.end(), fR.begin(), fR.end());
        }
    } else {
        RB rb(sr, 2, buildRubberBandOptions(p, true), 1.0 / tempo, pitchScale);
        rb.setFormantScale(formantScale);
        rb.setExpectedInputDuration(static_cast<size_t>(total));

        for (int64_t pos = 0; pos < total; pos += kBlock) {
            if (exportCancel_.load()) { outError = "Отменено"; return false; }
            size_t count = static_cast<size_t>(std::min<int64_t>(kBlock, total - pos));
            const float* inPtrs[2] = { master_.left.data() + pos, master_.right.data() + pos };
            rb.study(inPtrs, count, (pos + static_cast<int64_t>(count)) >= total);
            exportProgress_.store(0.25f * (static_cast<float>(pos + count) / total));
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
                rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + got);
                rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + got);
            }
            exportProgress_.store(0.25f + 0.40f * (static_cast<float>(pos + count) / total));
        }
    }

    if (exportCancel_.load()) { outError = "Отменено"; return false; }

    if (!p.bypass) {
        SimpleReverb rev;
        rev.prepare(sr);
        float gain = dbToLinear(p.gainDb);
        int64_t n = rendered.frames();
        for (int64_t i = 0; i < n; ++i) {
            float l = rendered.left[static_cast<size_t>(i)];
            float r = rendered.right[static_cast<size_t>(i)];
            rev.processStereo(l, r, p.reverbMix, p.reverbRoom, p.reverbDamp);
            rendered.left[static_cast<size_t>(i)] = l * gain;
            rendered.right[static_cast<size_t>(i)] = r * gain;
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
