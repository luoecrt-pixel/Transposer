package com.pitchmaster.pro

import ai.onnxruntime.OnnxTensor
import ai.onnxruntime.OrtEnvironment
import ai.onnxruntime.OrtSession
import ai.onnxruntime.TensorInfo
import android.content.Context
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileOutputStream
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import kotlin.math.min

data class MdxModelInfo(
    val fileName: String,
    val path: String,
    val sizeBytes: Long,
    val nFft: Int,
    val dimF: Int,
    val dimT: Int,
    val compensate: Float,
    val hopLength: Int = 1024
)

object MdxSeparator {
    val SUPPORTED_N_FFT = listOf(4096, 6144, 7680, 8192, 16384)
    private const val HOP_LENGTH = 1024
    private const val TARGET_SR = 44100

    fun modelsDir(context: Context): File =
        File(context.filesDir, "mdx_models").apply { if (!exists()) mkdirs() }

    private fun guessParams(fileName: String, dimF: Int): Pair<Int, Float> {
        val lower = fileName.lowercase()
        val (rawNfft, comp) = when {
            "kuielab" in lower -> 4096 to 1.035f
            "voc_ft" in lower || "inst_hq_3" in lower || "inst_hq_4" in lower || "inst_hq_5" in lower ||
                "inst_main" in lower || "reverb_hq" in lower || "23_hp" in lower -> 7680 to 1.021f
            "kim_vocal" in lower || "kim_inst" in lower || "inst_hq_1" in lower || "inst_hq_2" in lower ||
                "mdx23c" in lower -> 6144 to 1.043f
            "crowd" in lower || "kara" in lower -> 6144 to 1.035f
            "uvr-mdx-net" in lower && dimF == 3072 -> 7680 to 1.035f
            "uvr-mdx-net" in lower && dimF == 2048 -> 6144 to 1.035f
            else -> {
                val fit = SUPPORTED_N_FFT.firstOrNull { it / 2 + 1 >= dimF } ?: 7680
                fit to 1.035f
            }
        }
        val validNfft = if (rawNfft / 2 + 1 >= dimF) rawNfft else (SUPPORTED_N_FFT.firstOrNull { it / 2 + 1 >= dimF } ?: 16384)
        return validNfft to comp
    }

    fun inspectModel(file: File, nFftOverride: Int? = null): MdxModelInfo {
        require(file.exists() && file.length() > 1024) { "Файл модели пуст или не найден" }
        val env = OrtEnvironment.getEnvironment()
        val opts = OrtSession.SessionOptions().apply {
            setIntraOpNumThreads(1)
            setOptimizationLevel(OrtSession.SessionOptions.OptLevel.NO_OPT)
        }
        val (dimF, dimT) = opts.use {
            env.createSession(file.absolutePath, it).use { session ->
                val nodeInfo = session.inputInfo.values.firstOrNull()
                    ?: error("Модель не имеет входного тензора")
                val tInfo = nodeInfo.info as? TensorInfo
                    ?: error("Вход модели не является тензором")
                val shape = tInfo.shape
                require(shape.size == 4 && shape[1] == 4L) {
                    "Ожидается MDX-Net формата [1, 4, dim_f, dim_t], получено: ${shape.joinToString("x")}"
                }
                val f = shape[2].toInt()
                val t = if (shape[3] > 0L) shape[3].toInt() else 256
                require(f in 256..16385 && t in 16..4096) {
                    "Неподдерживаемые размеры тензора: dim_f=$f, dim_t=$t"
                }
                f to t
            }
        }
        val (guessedNfft, comp) = guessParams(file.name, dimF)
        val nFft = if (nFftOverride != null && nFftOverride in SUPPORTED_N_FFT && nFftOverride / 2 + 1 >= dimF) {
            nFftOverride
        } else {
            guessedNfft
        }
        return MdxModelInfo(
            fileName = file.name,
            path = file.absolutePath,
            sizeBytes = file.length(),
            nFft = nFft,
            dimF = dimF,
            dimT = dimT,
            compensate = comp,
            hopLength = HOP_LENGTH
        )
    }

    // Runs streaming overlap-add MDX-Net inference from a 44.1 kHz 32-bit float stereo WAV to outWav.
    fun separateWav(
        model: MdxModelInfo,
        inWav: File,
        outWav: File,
        onProgress: (Float) -> Unit,
        isCancelled: () -> Boolean
    ) {
        val dataBytes = (inWav.length() - 44L).coerceAtLeast(0L)
        val totalFrames = dataBytes / 8L // stereo float32 = 8 bytes/frame
        require(totalFrames > 0L) { "Пустой входной аудиофайл" }

        val chunkSize = NativeAudioBridge.nativeMdxStftPrepare(
            model.nFft, model.hopLength, model.dimF, model.dimT
        )
        require(chunkSize > 0) {
            "Несовместимые параметры STFT (n_fft=${model.nFft}, dim_f=${model.dimF}, dim_t=${model.dimT})"
        }

        val trim = min(model.nFft, chunkSize / 6)
        val fade = min(8192, chunkSize / 8)
        val validLen = chunkSize - 2 * trim
        val step = (validLen - fade).coerceAtLeast(1024)
        val totalChunks = ((totalFrames + step - 1) / step).coerceAtLeast(1L)
        val tensorElems = 4 * model.dimF * model.dimT

        val inL = FloatArray(chunkSize)
        val inR = FloatArray(chunkSize)
        val outL = FloatArray(chunkSize)
        val outR = FloatArray(chunkSize)
        val tensorBuf = FloatArray(tensorElems)
        val prevTailL = FloatArray(fade)
        val prevTailR = FloatArray(fade)
        val ioBytes = ByteArray(chunkSize * 8)
        val ioBb = ByteBuffer.wrap(ioBytes).order(ByteOrder.LITTLE_ENDIAN)

        val env = OrtEnvironment.getEnvironment()
        val threads = min(4, Runtime.getRuntime().availableProcessors().coerceAtLeast(1))
        val opts = OrtSession.SessionOptions().apply {
            setIntraOpNumThreads(threads)
            setOptimizationLevel(OrtSession.SessionOptions.OptLevel.ALL_OPT)
        }

        var success = false
        var raf: RandomAccessFile? = null
        var bos: BufferedOutputStream? = null

        try {
            opts.use { so ->
                env.createSession(model.path, so).use { session ->
                    val inputName = session.inputNames.first()
                    val shape = longArrayOf(1L, 4L, model.dimF.toLong(), model.dimT.toLong())

                    raf = RandomAccessFile(inWav, "r")
                    bos = BufferedOutputStream(FileOutputStream(outWav), 65536)
                    writeFloatWavHeader(bos!!, TARGET_SR, totalFrames)

                    var writtenFrames = 0L
                    var chunkIdx = 0L

                    fun readWindow(startFrame: Long) {
                        inL.fill(0f)
                        inR.fill(0f)
                        val srcStart = startFrame.coerceAtLeast(0L)
                        val srcEnd = (startFrame + chunkSize).coerceAtMost(totalFrames)
                        val count = (srcEnd - srcStart).toInt()
                        if (count <= 0) return
                        val dstOff = (srcStart - startFrame).toInt()
                        val byteCount = count * 8
                        raf!!.seek(44L + srcStart * 8L)
                        var readTotal = 0
                        while (readTotal < byteCount) {
                            val r = raf!!.read(ioBytes, readTotal, byteCount - readTotal)
                            if (r <= 0) break
                            readTotal += r
                        }
                        val gotFrames = readTotal / 8
                        ioBb.clear()
                        for (i in 0 until gotFrames) {
                            inL[dstOff + i] = ioBb.float
                            inR[dstOff + i] = ioBb.float
                        }
                    }

                    fun emitFrames(srcOff: Int, count: Int, crossfadeFromTail: Boolean) {
                        if (count <= 0) return
                        ioBb.clear()
                        val invFade = if (fade > 0) 1f / fade.toFloat() else 1f
                        for (i in 0 until count) {
                            val l: Float
                            val r: Float
                            if (crossfadeFromTail && i < fade) {
                                val w = i.toFloat() * invFade
                                l = prevTailL[i] * (1f - w) + outL[srcOff + i] * w
                                r = prevTailR[i] * (1f - w) + outR[srcOff + i] * w
                            } else {
                                l = outL[srcOff + i]
                                r = outR[srcOff + i]
                            }
                            ioBb.putFloat(l)
                            ioBb.putFloat(r)
                        }
                        bos!!.write(ioBytes, 0, count * 8)
                        writtenFrames += count
                    }

                    while (writtenFrames < totalFrames) {
                        if (isCancelled()) error("Отменено")

                        val outStart = chunkIdx * step.toLong()
                        readWindow(outStart - trim.toLong())

                        if (!NativeAudioBridge.nativeMdxStftForward(inL, inR, tensorBuf)) {
                            error("Ошибка прямого STFT")
                        }
                        if (isCancelled()) error("Отменено")

                        OnnxTensor.createTensor(env, FloatBuffer.wrap(tensorBuf), shape).use { inTensor ->
                            session.run(mapOf(inputName to inTensor)).use { results ->
                                val outVal = results[0] as? OnnxTensor
                                    ?: error("Некорректный выходной тензор модели")
                                val fb = outVal.floatBuffer
                                fb.rewind()
                                require(fb.remaining() >= tensorElems) { "Неожиданный размер выхода модели" }
                                fb.get(tensorBuf, 0, tensorElems)
                            }
                        }
                        if (isCancelled()) error("Отменено")

                        if (!NativeAudioBridge.nativeMdxStftInverse(tensorBuf, outL, outR, model.compensate)) {
                            error("Ошибка обратного iSTFT")
                        }

                        val remaining = (totalFrames - writtenFrames).toInt()
                        val toEmit = min(step, remaining)
                        emitFrames(trim, toEmit, crossfadeFromTail = chunkIdx > 0L)

                        if (writtenFrames < totalFrames) {
                            System.arraycopy(outL, trim + step, prevTailL, 0, fade)
                            System.arraycopy(outR, trim + step, prevTailR, 0, fade)
                        }

                        chunkIdx++
                        onProgress((chunkIdx.toFloat() / totalChunks.toFloat()).coerceIn(0f, 1f))
                    }
                    bos!!.flush()
                    success = true
                }
            }
        } finally {
            runCatching { raf?.close() }
            runCatching { bos?.close() }
            NativeAudioBridge.nativeMdxStftRelease()
            if (!success) runCatching { outWav.delete() }
        }
    }

    private fun writeFloatWavHeader(out: BufferedOutputStream, sampleRate: Int, frames: Long) {
        val dataBytes = (frames * 8L).coerceAtMost(0xFFFFF000L)
        val hdr = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
        hdr.put("RIFF".toByteArray())
        hdr.putInt((36L + dataBytes).toInt())
        hdr.put("WAVE".toByteArray())
        hdr.put("fmt ".toByteArray())
        hdr.putInt(16)
        hdr.putShort(3) // IEEE float
        hdr.putShort(2) // stereo
        hdr.putInt(sampleRate)
        hdr.putInt(sampleRate * 8)
        hdr.putShort(8)
        hdr.putShort(32)
        hdr.put("data".toByteArray())
        hdr.putInt(dataBytes.toInt())
        out.write(hdr.array())
    }
}
