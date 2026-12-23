#include <jni.h>
#include "AudioEngine.h"
#include <memory>
#include <string>

static std::unique_ptr<AudioEngine> gEngine;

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
    jint transients, jint phase, jint window, jint channelsMode, jint detector,
    jint ssMode,
    jfloat revMix, jfloat revRoom, jfloat revDamp,
    jfloat gainDb, jboolean limiterEnabled, jfloat ceilingDb, jboolean bypass,
    jfloat smear, jfloat freqShiftHz, jfloat drift
) {
    if (!gEngine) return;
    DspParams p;
    p.engine = engine;
    p.pitchSemitones = pitch;
    p.tempoRatio = tempo;
    p.preserveFormants = preserveFormants == JNI_TRUE;
    p.formantSemitones = formantShift;
    p.transients = transients;
    p.phase = phase;
    p.window = window;
    p.channelsMode = channelsMode;
    p.detector = detector;
    p.signalsmithMode = ssMode;
    p.reverbMix = revMix;
    p.reverbRoom = revRoom;
    p.reverbDamp = revDamp;
    p.gainDb = gainDb;
    p.limiterEnabled = limiterEnabled == JNI_TRUE;
    p.limiterCeilingDb = ceilingDb;
    p.bypass = bypass == JNI_TRUE;
    p.smear = smear;
    p.freqShiftHz = freqShiftHz;
    p.drift = drift;
    gEngine->updateParams(p);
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

} // extern "C"
