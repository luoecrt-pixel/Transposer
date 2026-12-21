#include "AudioEngine.h"
#include "AudioFileIO.h"
#include "SincResampler.h"
#include <algorithm>
#include <cmath>
#include <cstring>

using RB = RubberBand::RubberBandStretcher;

AudioEngine::AudioEngine() {
    inL_.resize(2048);
    inR_.resize(2048);
    outL_.resize(2048);
    outR_.resize(2048);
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

void AudioEngine::openStream(int sampleRate) {
    closeStream();
    oboe::AudioStreamBuilder builder;
    builder.setDirection(oboe::Direction::Output)
        ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
        ->setSharingMode(oboe::SharingMode::Shared)
        ->setFormat(oboe::AudioFormat::Float)
        ->setChannelCount(2)
        ->setSampleRate(sampleRate)
        ->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Best)
        ->setDataCallback(this);

    oboe::Result res = builder.openStream(stream_);
    if (res != oboe::Result::OK) {
        // Fallback without forcing sample rate
        builder.setSampleRate(oboe::kUnspecified);
        res = builder.openStream(stream_);
    }
    if (res == oboe::Result::OK && stream_) {
        stream_->requestStart();
    }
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
    std::lock_guard<std::mutex> lock(dspMutex_);
    bool ok = AudioFileIO::loadAudioFile(path, extLower, master_, trackInfo_, outError);
    if (!ok) return false;

    if (!overrideCodec.empty()) {
        trackInfo_.codecName = overrideCodec;
        trackInfo_.isLossy = overrideLossy;
        if (overrideLossy) trackInfo_.bitsPerSample = 0;
    }

    readPos_.store(0.0);
    ssFracAccum_ = 0.0;
    loopEnabled_.store(false);
    loopStart_.store(0);
    loopEnd_.store(master_.frames());
    reverb_.prepare(master_.sampleRate);
    limiter_.prepare(master_.sampleRate);
    rebuildStretchersLocked(activeParams_);
    openStream(master_.sampleRate);
    return true;
}

RB::Options AudioEngine::buildRubberBandOptions(const DspParams& p, bool offline) {
    RB::Options opts = offline ? RB::OptionProcessOffline : RB::OptionProcessRealTime;
    opts |= (p.engine == static_cast<int>(EngineType::RUBBERBAND_R3)) ? RB::OptionEngineFiner : RB::OptionEngineFaster;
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
    opts |= RB::OptionPitchHighQuality;
    return opts;
}

void AudioEngine::rebuildStretchersLocked(const DspParams& p) {
    int sr = std::max(8000, master_.sampleRate);
    if (p.engine == static_cast<int>(EngineType::RUBBERBAND_R3) ||
        p.engine == static_cast<int>(EngineType::RUBBERBAND_R2)) {
        rb_ = std::make_unique<RB>(sr, 2, buildRubberBandOptions(p, false));
        rb_->setMaxProcessSize(1024);
        rb_->setTimeRatio(1.0 / std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0));
        rb_->setPitchScale(std::pow(2.0, static_cast<double>(p.pitchSemitones) / 12.0));
        rb_->setFormantScale(std::pow(2.0, static_cast<double>(p.formantSemitones) / 12.0));
    } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        ss_ = std::make_unique<signalsmith::stretch::SignalsmithStretch<float>>();
        if (p.signalsmithMode == 1) {
            ss_->configure(2, static_cast<int>(sr * 0.12f), static_cast<int>(sr * 0.015f));
        } else if (p.signalsmithMode == 2) {
            ss_->presetCheaper(2, static_cast<float>(sr));
        } else {
            ss_->presetDefault(2, static_cast<float>(sr));
        }
        ss_->setTransposeSemitones(p.pitchSemitones, std::min(0.45f, 8000.0f / sr));
        ss_->setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);
        ssFracAccum_ = 0.0;
    }
}

void AudioEngine::setPlaying(bool play) {
    if (master_.empty()) return;
    playing_.store(play);
}

void AudioEngine::seekToFrame(int64_t frame) {
    int64_t clamped = std::clamp<int64_t>(frame, 0, std::max<int64_t>(0, master_.frames() - 1));
    std::lock_guard<std::mutex> lock(dspMutex_);
    readPos_.store(static_cast<double>(clamped));
    ssFracAccum_ = 0.0;
    if (rb_) rb_->reset();
    if (ss_) ss_->reset();
}

void AudioEngine::setLoop(bool enabled, int64_t startFrame, int64_t endFrame) {
    int64_t total = master_.frames();
    int64_t s = std::clamp<int64_t>(startFrame, 0, std::max<int64_t>(0, total - 1));
    int64_t e = std::clamp<int64_t>(endFrame, s + 1, std::max<int64_t>(1, total));
    loopStart_.store(s);
    loopEnd_.store(e);
    loopEnabled_.store(enabled);
}

void AudioEngine::updateParams(const DspParams& newParams) {
    std::lock_guard<std::mutex> lock(paramMutex_);
    pendingParams_ = newParams;
    paramsDirty_ = true;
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
            float v = std::max(
                std::abs(master_.left[static_cast<size_t>(i)]),
                std::abs(master_.right[static_cast<size_t>(i)])
            );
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

    // Apply pending parameter updates
    {
        std::unique_lock<std::mutex> pl(paramMutex_, std::try_to_lock);
        if (pl.owns_lock() && paramsDirty_) {
            bool needRebuild =
                (pendingParams_.engine != activeParams_.engine) ||
                (pendingParams_.window != activeParams_.window) ||
                (pendingParams_.channelsMode != activeParams_.channelsMode) ||
                (pendingParams_.signalsmithMode != activeParams_.signalsmithMode);
            activeParams_ = pendingParams_;
            paramsDirty_ = false;
            if (needRebuild) {
                rebuildStretchersLocked(activeParams_);
            } else {
                if (rb_ && (activeParams_.engine == 0 || activeParams_.engine == 1)) {
                    rb_->setTimeRatio(1.0 / std::clamp(static_cast<double>(activeParams_.tempoRatio), 0.25, 3.0));
                    rb_->setPitchScale(std::pow(2.0, static_cast<double>(activeParams_.pitchSemitones) / 12.0));
                    rb_->setFormantScale(std::pow(2.0, static_cast<double>(activeParams_.formantSemitones) / 12.0));
                    rb_->setFormantOption(activeParams_.preserveFormants ? RB::OptionFormantPreserved : RB::OptionFormantShifted);
                }
                if (ss_ && activeParams_.engine == 2) {
                    int sr = std::max(8000, master_.sampleRate);
                    ss_->setTransposeSemitones(activeParams_.pitchSemitones, std::min(0.45f, 8000.0f / sr));
                    ss_->setFormantSemitones(
                        activeParams_.preserveFormants ? activeParams_.formantSemitones : 0.0f,
                        activeParams_.preserveFormants
                    );
                }
            }
        }
    }

    const int64_t total = master_.frames();
    const bool loop = loopEnabled_.load();
    const int64_t loopS = loopStart_.load();
    const int64_t loopE = std::min(loopEnd_.load(), total);
    const DspParams& p = activeParams_;
    double pos = readPos_.load();

    if (static_cast<int32_t>(outL_.size()) < numFrames) {
        outL_.resize(static_cast<size_t>(numFrames));
        outR_.resize(static_cast<size_t>(numFrames));
    }

    if (p.bypass) {
        for (int32_t i = 0; i < numFrames; ++i) {
            int64_t idx = static_cast<int64_t>(pos);
            if (loop && idx >= loopE) {
                pos = static_cast<double>(loopS);
                idx = loopS;
            }
            if (idx >= total) {
                playing_.store(false);
                break;
            }
            out[i * 2] = master_.left[static_cast<size_t>(idx)];
            out[i * 2 + 1] = master_.right[static_cast<size_t>(idx)];
            pos += 1.0;
        }
        readPos_.store(pos);
        return oboe::DataCallbackResult::Continue;
    }

    if (p.engine == static_cast<int>(EngineType::TAPE_SINC)) {
        double rate = std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0);
        for (int32_t i = 0; i < numFrames; ++i) {
            if (loop && pos >= static_cast<double>(loopE)) pos = static_cast<double>(loopS);
            if (pos >= static_cast<double>(total - 1)) {
                playing_.store(false);
                break;
            }
            outL_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(master_.left, pos, rate, 20);
            outR_[static_cast<size_t>(i)] = SincResampler::sampleRealtime(master_.right, pos, rate, 20);
            pos += rate;
        }
    } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH) && ss_) {
        double rate = std::clamp(static_cast<double>(p.tempoRatio), 0.25, 3.0);
        ssFracAccum_ += numFrames * rate;
        int inFrames = static_cast<int>(std::floor(ssFracAccum_));
        ssFracAccum_ -= inFrames;
        if (static_cast<int>(inL_.size()) < inFrames) {
            inL_.resize(static_cast<size_t>(inFrames));
            inR_.resize(static_cast<size_t>(inFrames));
        }
        for (int i = 0; i < inFrames; ++i) {
            int64_t idx = static_cast<int64_t>(pos);
            if (loop && idx >= loopE) {
                pos = static_cast<double>(loopS);
                idx = loopS;
            }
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
        float* inPtrs[2] = {inL_.data(), inR_.data()};
        float* outPtrs[2] = {outL_.data(), outR_.data()};
        ss_->process(inPtrs, inFrames, outPtrs, numFrames);
    } else if (rb_) {
        int guard = 0;
        while (rb_->available() < numFrames && guard++ < 16) {
            constexpr int kFeed = 256;
            for (int i = 0; i < kFeed; ++i) {
                int64_t idx = static_cast<int64_t>(pos);
                if (loop && idx >= loopE) {
                    pos = static_cast<double>(loopS);
                    idx = loopS;
                }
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
            const float* inPtrs[2] = {inL_.data(), inR_.data()};
            rb_->process(inPtrs, kFeed, false);
        }
        float* outPtrs[2] = {outL_.data(), outR_.data()};
        size_t got = rb_->retrieve(outPtrs, static_cast<size_t>(numFrames));
        for (size_t i = got; i < static_cast<size_t>(numFrames); ++i) {
            outL_[i] = 0.0f;
            outR_[i] = 0.0f;
        }
    }

    readPos_.store(pos);
    const float gain = dbToLinear(p.gainDb);
    const float ceilLin = dbToLinear(p.limiterCeilingDb);
    for (int32_t i = 0; i < numFrames; ++i) {
        float l = outL_[static_cast<size_t>(i)];
        float r = outR_[static_cast<size_t>(i)];
        reverb_.processStereo(l, r, p.reverbMix, p.reverbRoom, p.reverbDamp);
        l *= gain;
        r *= gain;
        if (p.limiterEnabled) {
            limiter_.processStereo(l, r, ceilLin);
        }
        out[i * 2] = l;
        out[i * 2 + 1] = r;
    }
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
        // Offline 128-tap Kaiser-Sinc tape resampling
        int virtualInRate = static_cast<int>(std::llround(sr * tempo));
        SincResampler::resampleOffline(master_.left, rendered.left, std::max(1000, virtualInRate), sr, 64);
        if (exportCancel_.load()) {
            outError = "Отменено";
            return false;
        }
        exportProgress_.store(0.35f);
        SincResampler::resampleOffline(master_.right, rendered.right, std::max(1000, virtualInRate), sr, 64);
        exportProgress_.store(0.65f);
    } else if (p.engine == static_cast<int>(EngineType::SIGNALSMITH)) {
        signalsmith::stretch::SignalsmithStretch<float> ss;
        if (p.signalsmithMode == 1) {
            ss.configure(2, static_cast<int>(sr * 0.12f), static_cast<int>(sr * 0.015f));
        } else if (p.signalsmithMode == 2) {
            ss.presetCheaper(2, static_cast<float>(sr));
        } else {
            ss.presetDefault(2, static_cast<float>(sr));
        }
        ss.setTransposeSemitones(p.pitchSemitones, std::min(0.45f, 8000.0f / sr));
        ss.setFormantSemitones(p.preserveFormants ? p.formantSemitones : 0.0f, p.preserveFormants);
        int64_t pos = 0;
        double accum = 0.0;
        std::vector<float> oL(kBlock), oR(kBlock);
        while (pos < total) {
            if (exportCancel_.load()) {
                outError = "Отменено";
                return false;
            }
            accum += kBlock * tempo;
            int inCount = static_cast<int>(std::floor(accum));
            accum -= inCount;
            int64_t avail = std::min<int64_t>(inCount, total - pos);
            int outCount = (avail == inCount) ? static_cast<int>(kBlock) : std::max(1, static_cast<int>(std::llround(avail / tempo)));
            std::vector<float> iL(static_cast<size_t>(avail)), iR(static_cast<size_t>(avail));
            std::memcpy(iL.data(), master_.left.data() + pos, static_cast<size_t>(avail) * sizeof(float));
            std::memcpy(iR.data(), master_.right.data() + pos, static_cast<size_t>(avail) * sizeof(float));
            float* inPtrs[2] = {iL.data(), iR.data()};
            float* outPtrs[2] = {oL.data(), oR.data()};
            ss.process(inPtrs, static_cast<int>(avail), outPtrs, outCount);
            rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + outCount);
            rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + outCount);
            pos += avail;
            exportProgress_.store(0.65f * (static_cast<float>(pos) / total));
        }

        // Flush latency tail
        int lat = ss.outputLatency();
        if (lat > 0) {
            std::vector<float> fL(static_cast<size_t>(lat)), fR(static_cast<size_t>(lat));
            float* outPtrs[2] = {fL.data(), fR.data()};
            ss.flush(outPtrs, lat);
            rendered.left.insert(rendered.left.end(), fL.begin(), fL.end());
            rendered.right.insert(rendered.right.end(), fR.begin(), fR.end());
        }
    } else {
        // Two-pass Rubber Band offline mode for maximum quality
        RB rb(sr, 2, buildRubberBandOptions(p, true), 1.0 / tempo, pitchScale);
        rb.setFormantScale(formantScale);
        rb.setExpectedInputDuration(static_cast<size_t>(total));

        // Pass 1: study
        for (int64_t pos = 0; pos < total; pos += kBlock) {
            if (exportCancel_.load()) {
                outError = "Отменено";
                return false;
            }
            size_t count = static_cast<size_t>(std::min<int64_t>(kBlock, total - pos));
            const float* inPtrs[2] = {master_.left.data() + pos, master_.right.data() + pos};
            rb.study(inPtrs, count, (pos + static_cast<int64_t>(count)) >= total);
            exportProgress_.store(0.25f * (static_cast<float>(pos + count) / total));
        }

        // Pass 2: process
        std::vector<float> oL(kBlock), oR(kBlock);
        for (int64_t pos = 0; pos < total; pos += kBlock) {
            if (exportCancel_.load()) {
                outError = "Отменено";
                return false;
            }
            size_t count = static_cast<size_t>(std::min<int64_t>(kBlock, total - pos));
            const float* inPtrs[2] = {master_.left.data() + pos, master_.right.data() + pos};
            rb.process(inPtrs, count, (pos + static_cast<int64_t>(count)) >= total);
            while (rb.available() > 0) {
                size_t toRead = std::min<size_t>(kBlock, static_cast<size_t>(rb.available()));
                float* outPtrs[2] = {oL.data(), oR.data()};
                size_t got = rb.retrieve(outPtrs, toRead);
                rendered.left.insert(rendered.left.end(), oL.begin(), oL.begin() + got);
                rendered.right.insert(rendered.right.end(), oR.begin(), oR.begin() + got);
            }
            exportProgress_.store(0.25f + 0.40f * (static_cast<float>(pos + count) / total));
        }
    }

    if (exportCancel_.load()) {
        outError = "Отменено";
        return false;
    }

    // Apply reverb + gain in 32-bit float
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

    // Optional sample rate conversion (before limiting & dithering!)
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

    // Optional peak normalization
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

    // Limiter (prevents clipping on integer/lossy export; float can also be limited if enabled)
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
