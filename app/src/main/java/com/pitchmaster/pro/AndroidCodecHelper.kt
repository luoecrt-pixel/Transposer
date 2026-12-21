package com.pitchmaster.pro

import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaExtractor
import android.media.MediaFormat
import android.media.MediaMuxer
import android.os.Build
import java.io.BufferedOutputStream
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder

object AndroidCodecHelper {
    data class DecodedInfo(val wavFile: File, val codecLabel: String, val isLossy: Boolean)

    // Decodes any Android-supported audio (M4A/AAC/OGG/OPUS/etc.) into a 32-bit float WAV
    fun decodeToFloatWav(inputFile: File, outWavFile: File): DecodedInfo {
        val extractor = MediaExtractor()
        extractor.setDataSource(inputFile.absolutePath)
        var trackIdx = -1
        var inputFormat: MediaFormat? = null
        for (i in 0 until extractor.trackCount) {
            val fmt = extractor.getTrackFormat(i)
            val mime = fmt.getString(MediaFormat.KEY_MIME) ?: ""
            if (mime.startsWith("audio/")) {
                trackIdx = i
                inputFormat = fmt
                break
            }
        }
        require(trackIdx >= 0 && inputFormat != null) { "Аудиодорожка не найдена" }
        extractor.selectTrack(trackIdx)

        val mime = inputFormat.getString(MediaFormat.KEY_MIME) ?: "audio/unknown"
        val codecLabel = when {
            mime.contains("mp4a") || mime.contains("aac") -> "AAC/M4A"
            mime.contains("opus") -> "OPUS"
            mime.contains("vorbis") -> "OGG/Vorbis"
            mime.contains("flac") -> "FLAC"
            mime.contains("mpeg") -> "MP3"
            else -> mime.removePrefix("audio/").uppercase()
        }
        val isLossy = !mime.contains("flac") && !mime.contains("raw")

        // Request float PCM when supported to preserve headroom
        inputFormat.setInteger(MediaFormat.KEY_PCM_ENCODING, AudioFormat.ENCODING_PCM_FLOAT)
        val codec = MediaCodec.createDecoderByType(mime)
        codec.configure(inputFormat, null, null, 0)
        codec.start()

        var sampleRate = inputFormat.getInteger(MediaFormat.KEY_SAMPLE_RATE)
        var channels = inputFormat.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
        var pcmEncoding = AudioFormat.ENCODING_PCM_16BIT

        val fos = FileOutputStream(outWavFile)
        val bos = BufferedOutputStream(fos, 65536)
        bos.write(ByteArray(44)) // placeholder header
        var totalDataBytes = 0L
        val info = MediaCodec.BufferInfo()
        var sawInputEos = false
        var sawOutputEos = false
        val floatBuf = ByteBuffer.allocate(65536).order(ByteOrder.LITTLE_ENDIAN)

        try {
            while (!sawOutputEos) {
                if (!sawInputEos) {
                    val inIdx = codec.dequeueInputBuffer(10000)
                    if (inIdx >= 0) {
                        val buf = codec.getInputBuffer(inIdx)!!
                        val read = extractor.readSampleData(buf, 0)
                        if (read < 0) {
                            codec.queueInputBuffer(inIdx, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            sawInputEos = true
                        } else {
                            codec.queueInputBuffer(inIdx, 0, read, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                    }
                }

                val outIdx = codec.dequeueOutputBuffer(info, 10000)
                when {
                    outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        val outFmt = codec.outputFormat
                        sampleRate = outFmt.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                        channels = outFmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                        pcmEncoding = if (outFmt.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
                            outFmt.getInteger(MediaFormat.KEY_PCM_ENCODING)
                        } else {
                            AudioFormat.ENCODING_PCM_16BIT
                        }
                    }
                    outIdx >= 0 -> {
                        val outBuf = codec.getOutputBuffer(outIdx)!!
                        outBuf.position(info.offset)
                        outBuf.limit(info.offset + info.size)
                        outBuf.order(ByteOrder.LITTLE_ENDIAN)
                        if (info.size > 0) {
                            if (pcmEncoding == AudioFormat.ENCODING_PCM_FLOAT) {
                                val bytes = ByteArray(info.size)
                                outBuf.get(bytes)
                                bos.write(bytes)
                                totalDataBytes += bytes.size
                            } else {
                                // Convert 16-bit PCM to 32-bit float
                                val samples = info.size / 2
                                var i = 0
                                while (i < samples) {
                                    floatBuf.clear()
                                    val chunk = minOf(samples - i, floatBuf.capacity() / 4)
                                    repeat(chunk) {
                                        val s = outBuf.short.toFloat() / 32768f
                                        floatBuf.putFloat(s)
                                    }
                                    val nBytes = chunk * 4
                                    bos.write(floatBuf.array(), 0, nBytes)
                                    totalDataBytes += nBytes
                                    i += chunk
                                }
                            }
                        }
                        codec.releaseOutputBuffer(outIdx, false)
                        if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                            sawOutputEos = true
                        }
                    }
                }
            }
        } finally {
            bos.flush()
            bos.close()
            codec.stop()
            codec.release()
            extractor.release()
        }

        // Write proper IEEE float WAV header
        RandomAccessFile(outWavFile, "rw").use { raf ->
            val hdr = ByteBuffer.allocate(44).order(ByteOrder.LITTLE_ENDIAN)
            val blockAlign = (channels * 4).toShort()
            val byteRate = sampleRate * blockAlign
            hdr.put("RIFF".toByteArray())
            hdr.putInt((36 + totalDataBytes).toInt())
            hdr.put("WAVE".toByteArray())
            hdr.put("fmt ".toByteArray())
            hdr.putInt(16)
            hdr.putShort(3) // IEEE float
            hdr.putShort(channels.toShort())
            hdr.putInt(sampleRate)
            hdr.putInt(byteRate)
            hdr.putShort(blockAlign)
            hdr.putShort(32)
            hdr.put("data".toByteArray())
            hdr.putInt(totalDataBytes.toInt())
            raf.seek(0)
            raf.write(hdr.array())
        }
        return DecodedInfo(outWavFile, codecLabel, isLossy)
    }

    // Encodes a dithered 16-bit stereo WAV into M4A (AAC-LC) or OGG (Opus, API 29+)
    fun encodeWav16ToCompressed(
        wav16File: File,
        outFile: File,
        format: ExportFormat,
        sampleRate: Int,
        bitrateKbps: Int
    ) {
        val isOpus = (format == ExportFormat.OGG_OPUS)
        if (isOpus && Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
            error("Экспорт в OGG/Opus требует Android 10 или выше")
        }

        val mime = if (isOpus) MediaFormat.MIMETYPE_AUDIO_OPUS else MediaFormat.MIMETYPE_AUDIO_AAC
        val muxerFmt = if (isOpus) {
            MediaMuxer.OutputFormat.MUXER_OUTPUT_OGG
        } else {
            MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4
        }

        val mediaFormat = MediaFormat.createAudioFormat(mime, sampleRate, 2).apply {
            setInteger(MediaFormat.KEY_BIT_RATE, bitrateKbps * 1000)
            setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384)
            if (!isOpus) {
                setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            }
        }

        val codec = MediaCodec.createEncoderByType(mime)
        codec.configure(mediaFormat, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        codec.start()

        val muxer = MediaMuxer(outFile.absolutePath, muxerFmt)
        var muxerTrack = -1
        var muxerStarted = false
        val fis = FileInputStream(wav16File)
        fis.skip(44) // skip standard WAV header
        val readBuf = ByteArray(8192)
        val info = MediaCodec.BufferInfo()
        var sawInputEos = false
        var sawOutputEos = false
        var totalFramesFed = 0L

        try {
            while (!sawOutputEos) {
                if (!sawInputEos) {
                    val inIdx = codec.dequeueInputBuffer(10000)
                    if (inIdx >= 0) {
                        val buf = codec.getInputBuffer(inIdx)!!
                        buf.clear()
                        val toRead = minOf(readBuf.size, buf.capacity())
                        val read = fis.read(readBuf, 0, toRead)
                        if (read < 0) {
                            codec.queueInputBuffer(inIdx, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            sawInputEos = true
                        } else {
                            buf.put(readBuf, 0, read)
                            val ptsUs = (totalFramesFed * 1_000_000L) / sampleRate
                            totalFramesFed += read / 4L
                            codec.queueInputBuffer(inIdx, 0, read, ptsUs, 0)
                        }
                    }
                }

                val outIdx = codec.dequeueOutputBuffer(info, 10000)
                when {
                    outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED -> {
                        if (!muxerStarted) {
                            muxerTrack = muxer.addTrack(codec.outputFormat)
                            muxer.start()
                            muxerStarted = true
                        }
                    }
                    outIdx >= 0 -> {
                        val outBuf = codec.getOutputBuffer(outIdx)!!
                        if ((info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0 && info.size > 0 && muxerStarted) {
                            outBuf.position(info.offset)
                            outBuf.limit(info.offset + info.size)
                            muxer.writeSampleData(muxerTrack, outBuf, info)
                        }
                        codec.releaseOutputBuffer(outIdx, false)
                        if ((info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) {
                            sawOutputEos = true
                        }
                    }
                }
            }
        } finally {
            fis.close()
            codec.stop()
            codec.release()
            if (muxerStarted) muxer.stop()
            muxer.release()
        }
    }
}
