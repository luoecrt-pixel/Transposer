#include <jni.h>
#include "AudioEngine.h"
#include "MdxStft.h"
#include <mutex>
#include <algorithm>
#include <memory>
#include <string>

static std::unique_ptr<AudioEngine> gEngine;
static std::mutex gMdxMutex;
static MdxStft gMdxStft;

static std::string jstrToStd(JNIEnv* env, jstring jstr) {
    if (!jstr) return "";
    const char* chars = env->GetStringUTFChars(jstr, nullptr);
    std::string res(chars ? chars : "");
    env->ReleaseStringUTFChars(jstr, chars);
    return res;
}

extern "C" {

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeInit(JNIEnv*, jobject) {
    if (!gEngine) {
        gEngine = std::make_unique<AudioEngine>();
    }
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeRelease(JNIEnv*, jobject) {
    gEngine.reset();
    std::lock_guard<std::mutex> lock(gMdxMutex);
    gMdxStft.clear();
}

JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeLoadFile(
    JNIEnv* env, jobject,
    jstring path, jstring extLower, jstring overrideCodec, jboolean overrideLossy
) {
    if (!gEngine) gEngine = std::make_unique<AudioEngine>();
    std::string err;
    bool ok = gEngine->loadFile(
        jstrToStd(env, path),
        jstrToStd(env, extLower),
        jstrToStd(env, overrideCodec),
        overrideLossy == JNI_TRUE,
        err
    );
    return env->NewStringUTF(ok ? "" : err.c_str());
}

JNIEXPORT jlongArray JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetTrackMeta(JNIEnv* env, jobject) {
    jlongArray arr = env->NewLongArray(5);
    jlong data[5] = {0, 0, 0, 0, 0};
    if (gEngine) {
        auto info = gEngine->getTrackInfo();
        data[0] = info.sampleRate;
        data[1] = info.channels;
        data[2] = info.bitsPerSample;
        data[3] = (info.isFloat ? 1 : 0) | (info.isLossy ? 2 : 0);
        data[4] = info.totalFrames;
    }
    env->SetLongArrayRegion(arr, 0, 5, data);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetCodecName(JNIEnv* env, jobject) {
    if (!gEngine) return env->NewStringUTF("");
    return env->NewStringUTF(gEngine->getTrackInfo().codecName.c_str());
}

JNIEXPORT jfloatArray JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetWaveform(JNIEnv* env, jobject, jint bins) {
    std::vector<float> peaks = gEngine ? gEngine->getWaveformPeaks(bins) : std::vector<float>();
    jfloatArray arr = env->NewFloatArray(static_cast<jsize>(peaks.size()));
    if (!peaks.empty()) {
        env->SetFloatArrayRegion(arr, 0, static_cast<jsize>(peaks.size()), peaks.data());
    }
    return arr;
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeSetPlaying(JNIEnv*, jobject, jboolean play) {
    if (gEngine) gEngine->setPlaying(play == JNI_TRUE);
}

JNIEXPORT jboolean JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeIsPlaying(JNIEnv*, jobject) {
    return (gEngine && gEngine->isPlaying()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeSeek(JNIEnv*, jobject, jlong frame) {
    if (gEngine) gEngine->seekToFrame(frame);
}

JNIEXPORT jlong JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetPosition(JNIEnv*, jobject) {
    return gEngine ? gEngine->getCurrentFrame() : 0;
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeSetLoop(
    JNIEnv*, jobject, jboolean enabled, jlong startFrame, jlong endFrame
) {
    if (gEngine) gEngine->setLoop(enabled == JNI_TRUE, startFrame, endFrame);
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeUpdateParams(
    JNIEnv*, jobject,
    jint engine, jfloat pitch, jfloat tempo,
    jboolean preserveFormants, jfloat formantShift,
    jint window, jint channelsMode,
    jint ssMode,
    jfloat revMix, jfloat revRoom, jfloat revDamp,
    jfloat gainDb, jboolean limiterEnabled, jfloat ceilingDb, jboolean bypass,
    jfloat freqShiftHz,
    jint pitchModMode, jfloat driftDepth, jfloat driftSpeed,
    jfloat bandLowSt, jfloat bandMidSt, jfloat bandHighSt,
    jfloat hpssAmount, jfloat hpssLow, jfloat hpssMid, jfloat hpssHigh, jboolean hpssPreEngine,
    jfloat curveDepth,
    jboolean curveTopoMode, jfloat curveTopoPhase, jboolean curveTopoMobius,
    jint futureMode, jfloat futureAmount, jfloat futureHorizonMs, jfloat futureBrightnessHz,
    jfloat stemPrimaryGain, jfloat stemResidualGain
) {
    if (!gEngine) return;
    DspParams p;
    p.engine = engine;
    p.pitchSemitones = pitch;
    p.tempoRatio = tempo;
    p.preserveFormants = preserveFormants == JNI_TRUE;
    p.formantSemitones = std::clamp(static_cast<float>(formantShift), -30.0f, 12.0f);
    p.window = window;
    p.channelsMode = channelsMode;
    p.signalsmithMode = ssMode;
    p.reverbMix = revMix;
    p.reverbRoom = revRoom;
    p.reverbDamp = revDamp;
    p.gainDb = gainDb;
    p.limiterEnabled = limiterEnabled == JNI_TRUE;
    p.limiterCeilingDb = ceilingDb;
    p.bypass = bypass == JNI_TRUE;
    p.freqShiftHz = freqShiftHz;
    p.pitchModMode = pitchModMode;
    p.driftDepth = driftDepth;
    p.driftSpeed = driftSpeed;
    p.bandLowSt = bandLowSt;
    p.bandMidSt = bandMidSt;
    p.bandHighSt = bandHighSt;
    p.hpssAmount = std::clamp(static_cast<float>(hpssAmount), -1.0f, 1.0f);
    p.hpssLow = std::clamp(static_cast<float>(hpssLow), -1.0f, 1.0f);
    p.hpssMid = std::clamp(static_cast<float>(hpssMid), -1.0f, 1.0f);
    p.hpssHigh = std::clamp(static_cast<float>(hpssHigh), -1.0f, 1.0f);
    p.hpssPreEngine = hpssPreEngine == JNI_TRUE;
    p.curveDepth = std::clamp(static_cast<float>(curveDepth), 0.0f, 1.0f);
    p.curveTopoMode = curveTopoMode == JNI_TRUE;
    p.curveTopoPhase = std::clamp(static_cast<float>(curveTopoPhase), 0.0f, 1.0f);
    p.curveTopoMobius = curveTopoMobius == JNI_TRUE;
    p.futureMode = std::clamp(static_cast<int>(futureMode), 0, 3);
    p.futureAmount = std::clamp(static_cast<float>(futureAmount), 0.0f, 1.0f);
    p.futureHorizonMs = std::clamp(static_cast<float>(futureHorizonMs), 50.0f, 1500.0f);
    p.futureBrightnessHz = std::clamp(static_cast<float>(futureBrightnessHz), 300.0f, 12000.0f);
    p.stemPrimaryGain = std::clamp(static_cast<float>(stemPrimaryGain), 0.0f, 1.0f);
    p.stemResidualGain = std::clamp(static_cast<float>(stemResidualGain), 0.0f, 1.0f);
    gEngine->updateParams(p);
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeUpdatePitchCurve(
    JNIEnv* env, jobject, jfloatArray packed
) {
    if (!gEngine || !packed) return;
    jsize len = env->GetArrayLength(packed);
    if (len < kCurveNodeCount * 5) return;
    jfloat* vals = env->GetFloatArrayElements(packed, nullptr);
    if (!vals) return;
    PitchCurveArray nodes = makeDefaultPitchCurve();
    for (int i = 0; i < kCurveNodeCount; ++i) {
        int base = i * 5;
        nodes[i].enabled = vals[base + 0] > 0.5f;
        nodes[i].type = std::clamp(static_cast<int>(vals[base + 1]), 0, 2);
        nodes[i].freqHz = std::clamp(vals[base + 2], 20.0f, 20000.0f);
        nodes[i].gainSt = std::clamp(vals[base + 3], -12.0f, 12.0f);
        nodes[i].q = std::clamp(vals[base + 4], 0.15f, 8.0f);
    }
    env->ReleaseFloatArrayElements(packed, vals, JNI_ABORT);
    gEngine->updatePitchCurve(nodes);
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeUpdateTopoCurve(
    JNIEnv* env, jobject, jfloatArray values
) {
    if (!gEngine || !values) return;
    jsize len = env->GetArrayLength(values);
    if (len < kTopoPointCount) return;
    jfloat* vals = env->GetFloatArrayElements(values, nullptr);
    if (!vals) return;
    TopoCurveArray topo = makeDefaultTopoCurve();
    for (int i = 0; i < kTopoPointCount; ++i) {
        topo[static_cast<size_t>(i)] = std::clamp(static_cast<float>(vals[i]), -12.0f, 12.0f);
    }
    env->ReleaseFloatArrayElements(values, vals, JNI_ABORT);
    gEngine->updateTopoCurve(topo);
}

JNIEXPORT jfloatArray JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetSpectrum(JNIEnv* env, jobject) {
    jfloatArray arr = env->NewFloatArray(kSpectrumBands);
    float buf[kSpectrumBands]{};
    if (gEngine) gEngine->getSpectrum(buf);
    env->SetFloatArrayRegion(arr, 0, kSpectrumBands, buf);
    return arr;
}

JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeStartLiveRecord(
    JNIEnv* env, jobject, jstring wavPath
) {
    if (!gEngine) return env->NewStringUTF("Движок не инициализирован");
    std::string err;
    bool ok = gEngine->startLiveRecord(jstrToStd(env, wavPath), err);
    return env->NewStringUTF(ok ? "" : err.c_str());
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeStopLiveRecord(JNIEnv*, jobject) {
    if (gEngine) gEngine->stopLiveRecord();
}

JNIEXPORT jboolean JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeIsLiveRecording(JNIEnv*, jobject) {
    return (gEngine && gEngine->isLiveRecording()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlong JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetLiveRecordFrames(JNIEnv*, jobject) {
    return gEngine ? gEngine->getLiveRecordFrames() : 0;
}

JNIEXPORT jint JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetLiveRecordSampleRate(JNIEnv*, jobject) {
    return gEngine ? gEngine->getLiveRecordSampleRate() : 44100;
}

JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeExport(
    JNIEnv* env, jobject,
    jstring outputPath, jint container, jint targetSr,
    jint dither, jboolean normalize, jfloat ceilingDb, jint flacComp
) {
    if (!gEngine) return env->NewStringUTF("Движок не инициализирован");
    ExportConfig cfg;
    cfg.container = static_cast<ExportContainer>(container);
    cfg.targetSampleRate = targetSr;
    cfg.dither = static_cast<DitherMode>(dither);
    cfg.normalize = normalize == JNI_TRUE;
    cfg.ceilingDb = ceilingDb;
    cfg.flacCompression = flacComp;
    std::string err;
    bool ok = gEngine->exportOffline(jstrToStd(env, outputPath), cfg, err);
    return env->NewStringUTF(ok ? "" : err.c_str());
}

JNIEXPORT jfloat JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeGetExportProgress(JNIEnv*, jobject) {
    return gEngine ? gEngine->getExportProgress() : 0.0f;
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeCancelExport(JNIEnv*, jobject) {
    if (gEngine) gEngine->cancelExport();
}


JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeExportForSeparation(
    JNIEnv* env, jobject, jstring wavPath
) {
    if (!gEngine) return env->NewStringUTF("Движок не инициализирован");
    std::string err;
    bool ok = gEngine->exportMasterForSeparation(jstrToStd(env, wavPath), 44100, err);
    return env->NewStringUTF(ok ? "" : err.c_str());
}

JNIEXPORT jstring JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeLoadStem(
    JNIEnv* env, jobject, jstring wavPath
) {
    if (!gEngine) return env->NewStringUTF("Движок не инициализирован");
    std::string err;
    bool ok = gEngine->loadStemFromWav(jstrToStd(env, wavPath), err);
    return env->NewStringUTF(ok ? "" : err.c_str());
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeClearStem(JNIEnv*, jobject) {
    if (gEngine) gEngine->clearStem();
}

JNIEXPORT jboolean JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeHasStem(JNIEnv*, jobject) {
    return (gEngine && gEngine->hasStem()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeMdxStftPrepare(
    JNIEnv*, jobject, jint nFft, jint hopLength, jint dimF, jint dimT
) {
    std::lock_guard<std::mutex> lock(gMdxMutex);
    if (!gMdxStft.prepare(nFft, hopLength, dimF, dimT)) return -1;
    return gMdxStft.chunkSize();
}

JNIEXPORT jboolean JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeMdxStftForward(
    JNIEnv* env, jobject, jfloatArray inL, jfloatArray inR, jfloatArray outTensor
) {
    std::lock_guard<std::mutex> lock(gMdxMutex);
    if (!gMdxStft.isPrepared() || !inL || !inR || !outTensor) return JNI_FALSE;
    const jsize needSamples = static_cast<jsize>(gMdxStft.chunkSize());
    const jsize needTensor = static_cast<jsize>(gMdxStft.tensorElements());
    if (env->GetArrayLength(inL) < needSamples ||
        env->GetArrayLength(inR) < needSamples ||
        env->GetArrayLength(outTensor) < needTensor) {
        return JNI_FALSE;
    }
    jfloat* pL = env->GetFloatArrayElements(inL, nullptr);
    jfloat* pR = env->GetFloatArrayElements(inR, nullptr);
    jfloat* pOut = env->GetFloatArrayElements(outTensor, nullptr);
    bool ok = (pL && pR && pOut);
    if (ok) gMdxStft.stft(pL, pR, pOut);
    if (pL) env->ReleaseFloatArrayElements(inL, pL, JNI_ABORT);
    if (pR) env->ReleaseFloatArrayElements(inR, pR, JNI_ABORT);
    if (pOut) env->ReleaseFloatArrayElements(outTensor, pOut, 0);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeMdxStftInverse(
    JNIEnv* env, jobject, jfloatArray inTensor, jfloatArray outL, jfloatArray outR, jfloat compensate
) {
    std::lock_guard<std::mutex> lock(gMdxMutex);
    if (!gMdxStft.isPrepared() || !inTensor || !outL || !outR) return JNI_FALSE;
    const jsize needSamples = static_cast<jsize>(gMdxStft.chunkSize());
    const jsize needTensor = static_cast<jsize>(gMdxStft.tensorElements());
    if (env->GetArrayLength(inTensor) < needTensor ||
        env->GetArrayLength(outL) < needSamples ||
        env->GetArrayLength(outR) < needSamples) {
        return JNI_FALSE;
    }
    jfloat* pIn = env->GetFloatArrayElements(inTensor, nullptr);
    jfloat* pL = env->GetFloatArrayElements(outL, nullptr);
    jfloat* pR = env->GetFloatArrayElements(outR, nullptr);
    bool ok = (pIn && pL && pR);
    if (ok) gMdxStft.istft(pIn, pL, pR, static_cast<float>(compensate));
    if (pIn) env->ReleaseFloatArrayElements(inTensor, pIn, JNI_ABORT);
    if (pL) env->ReleaseFloatArrayElements(outL, pL, 0);
    if (pR) env->ReleaseFloatArrayElements(outR, pR, 0);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_pitchmaster_pro_NativeAudioBridge_nativeMdxStftRelease(JNIEnv*, jobject) {
    std::lock_guard<std::mutex> lock(gMdxMutex);
    gMdxStft.clear();
}

} // extern "C"
