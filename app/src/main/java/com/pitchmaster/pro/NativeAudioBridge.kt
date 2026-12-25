package com.pitchmaster.pro

object NativeAudioBridge {
    init {
        System.loadLibrary("pitchmaster")
    }

    external fun nativeInit()
    external fun nativeRelease()
    external fun nativeLoadFile(
        path: String,
        extLower: String,
        overrideCodec: String,
        overrideLossy: Boolean
    ): String

    external fun nativeGetTrackMeta(): LongArray
    external fun nativeGetCodecName(): String
    external fun nativeGetWaveform(bins: Int): FloatArray

    external fun nativeSetPlaying(play: Boolean)
    external fun nativeIsPlaying(): Boolean
    external fun nativeSeek(frame: Long)
    external fun nativeGetPosition(): Long
    external fun nativeSetLoop(enabled: Boolean, startFrame: Long, endFrame: Long)

    external fun nativeUpdateParams(
        engine: Int,
        pitch: Float,
        tempo: Float,
        preserveFormants: Boolean,
        formantShift: Float,
        window: Int,
        channelsMode: Int,
        ssMode: Int,
        revMix: Float,
        revRoom: Float,
        revDamp: Float,
        gainDb: Float,
        limiterEnabled: Boolean,
        ceilingDb: Float,
        bypass: Boolean,
        freqShiftHz: Float,
        pitchModMode: Int,
        driftDepth: Float,
        driftSpeed: Float,
        bandLowSt: Float,
        bandMidSt: Float,
        bandHighSt: Float,
        hpssAmount: Float,
        hpssLow: Float,
        hpssMid: Float,
        hpssHigh: Float,
        hpssPreEngine: Boolean,
        curveDepth: Float,
        curveTopoMode: Boolean,
        curveTopoPhase: Float,
        curveTopoMobius: Boolean,
        futureMode: Int,
        futureAmount: Float,
        futureHorizonMs: Float,
        futureBrightnessHz: Float,
        stemPrimaryGain: Float,
        stemResidualGain: Float
    )

    external fun nativeUpdatePitchCurve(packed: FloatArray)
    external fun nativeUpdateTopoCurve(values: FloatArray)
    external fun nativeGetSpectrum(): FloatArray

    external fun nativeStartLiveRecord(wavPath: String): String
    external fun nativeStopLiveRecord()
    external fun nativeIsLiveRecording(): Boolean
    external fun nativeGetLiveRecordFrames(): Long
    external fun nativeGetLiveRecordSampleRate(): Int

    external fun nativeExport(
        outputPath: String,
        container: Int,
        targetSr: Int,
        dither: Int,
        normalize: Boolean,
        ceilingDb: Float,
        flacComp: Int
    ): String

    external fun nativeGetExportProgress(): Float
    external fun nativeCancelExport()

    external fun nativeExportForSeparation(wavPath: String): String
    external fun nativeLoadStem(wavPath: String): String
    external fun nativeClearStem()
    external fun nativeHasStem(): Boolean
    external fun nativeMdxStftPrepare(nFft: Int, hopLength: Int, dimF: Int, dimT: Int): Int
    external fun nativeMdxStftForward(inL: FloatArray, inR: FloatArray, outTensor: FloatArray): Boolean
    external fun nativeMdxStftInverse(inTensor: FloatArray, outL: FloatArray, outR: FloatArray, compensate: Float): Boolean
    external fun nativeMdxStftRelease()
}
