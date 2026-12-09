// nx_snd.cpp -- sound driver for the Switch build, replacing
// snd_driver_xaudio2.cpp / snd_driver_xaudio2_dsp.cpp (excluded).
//
// The engine's own sound code (snd.cpp and friends) does everything up to the
// voice: picking aliases, 3D panning into a per-channel speaker map, distance
// and occlusion levels, pitch, start delays, and the stream reader
// (snd_stream.cpp) that pages streamed sounds out of the .iwd archives. What
// XAudio2 did below that -- decode, resample, mix, play -- is done here: a
// software mixer on its own thread feeding libnx audout (48 kHz, stereo,
// 16-bit), with the engine talking to it through the same SD_* entry points,
// mirroring snd_driver_xaudio2.cpp call for call.
//
// Formats: PCM 16-bit, MS-ADPCM (the streamed voice lines) and xWMA (most
// loaded sounds), the last through FFmpeg's WMA v2 decoder. Not reproduced
// yet: the reverb bus, the per-voice low-pass / futz DSP and the master EQ /
// limiter.
//
// IMPORTANT: SD_Xaudio2CanInit MUST return true and SD_Init MUST succeed --
// Sys_StreamSleep blocks the shared stream thread on sndInitializedEvent,
// which only gets set when the sound system initializes; killing sound init
// would also kill texture streaming. SD_Init succeeds even when audout does
// not start (the mixer then never runs and the game is silent).
#include <sound/snd_driver_xaudio2.h>
#include <sound/snd.h>
#include <sound/snd_db.h>
#include <sound/snd_dvar.h>
#include <sound/snd_stream.h>
#include <sound/snd_utils.h>
#include <sound/snd_public_async.h>
#include <universal/dvar.h>
#include <universal/profile.h>
#include <qcommon/common.h>

#include <malloc.h>
#include <math.h>
#include <stddef.h>
#include <string.h>
#if defined(__aarch64__) && !defined(_MSC_VER)
#include <arm_neon.h>
#endif

#include <switch.h>
#include <binklib/bink_audio.h>
#ifdef KISAK_SP
#include <game_mp/g_zmsaver_sp.h>
#endif

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mem.h>
#include <libavutil/log.h>
}

// The WMA v2 decoder by name: avcodec_find_decoder would pull in the whole
// codec list, and every codec with it. FFCodec starts with its AVCodec.
extern "C" const AVCodec ff_wmav2_decoder;

namespace {

enum {
    NX_SND_RATE = 48000,
    NX_MIX_FRAMES = 1024,                        // ~21 ms per buffer
    NX_OUT_BUFFERS = 4,                          // ~85 ms of output queued
    NX_OUT_BYTES = NX_MIX_FRAMES * 2 * 2,        // stereo int16
    NX_ADPCM_BLOCK_BYTES = 262,                  // per channel; the PC driver's nBlockAlign
    NX_ADPCM_BLOCK_FRAMES = 2 * NX_ADPCM_BLOCK_BYTES - 12,   // 512
    NX_STAGE_FRAMES = 4096,                      // an ADPCM block (512) or a WMA frame (2048)
    NX_WMA_BLOCK_STEREO = 4096,                  // the PC driver's nBlockAlign for xWMA
    NX_WMA_BLOCK_MONO = 2230,
};

struct NxVoice {
    bool active;        // created: g_sd.voices[i] was non-null
    bool running;       // XAudio2 Start / Stop
    bool finished;      // an in-memory sound has played to its end
    bool stream;
    bool looping;
    snd_asset_format format;
    unsigned channels;
    unsigned rate;
    unsigned totalFrames;     // frame_count of the asset
    unsigned framesOut;       // source frames handed to the resampler
    unsigned skipFrames;      // residual frames to discard after a seek

    // In-memory source.
    const uint8_t *data;
    unsigned dataSize;
    unsigned nextUnit;        // next ADPCM block, PCM frame or WMA packet
    unsigned totalUnits;      // WMA: packets (the seek table count)

    // Stream source: up to two windows, played in order. A window the mixer
    // has finished is flagged here and released on the main thread.
    struct Window { const uint8_t *data; unsigned size; unsigned offset; int index; } queue[2];
    int queueHead, queueCount;
    char *windows[2];          // what Snd_StreamAcquireWindow handed out, by buffer index
    bool windowDone[2];
    unsigned submitted;        // StreamVoice::bufferQueuedCount

    bool stageIsFloat;
    unsigned stageFrames, stagePos;

    // Resampler.
    float cur[2], next[2];
    float frac;
    bool primed;

    // Set by SD_UpdateVoice.
    float gain[2][2];          // [input channel][L, R]
    float pitch;
    uint64_t samplesPlayed;

    // Decoded frames not yet consumed. Placed at the tail so createVoice()
    // only zeroes the ~176-byte control header instead of 32 KiB per start.
    // WMA stages directly as float to skip float -> int16 -> float round-tripping;
    // mutually exclusive via stageIsFloat.
    union {
        int16_t stage[NX_STAGE_FRAMES * 2];
        float stageF[NX_STAGE_FRAMES * 2];
    };
};

NxVoice s_voice[SND_MAX_VOICES];
int s_pendingTimeshift[SND_MAX_VOICES];
RMutex s_voiceLock[SND_MAX_VOICES];
RMutex s_cinematicLock;
BinkAudioQueue *s_cinematicAudio;

// A WMA decoder per voice slot, kept across sounds (flushed when the next one
// has the same rate and channels) and apart from NxVoice, which is cleared on
// every start. xWMA is a run of fixed-size packets (the asset's seek table
// counts them) of WMA v2 with no extradata; FFmpeg's own xWMA demuxer fills
// in the same six bytes. Packets are copied to a padded buffer because the
// decoder reads up to AV_INPUT_BUFFER_PADDING_SIZE past the end.
struct NxWma {
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *packet;
    unsigned rate, channels;
    bool draining;
    unsigned frameLeft;   // samples of d.frame not yet handed to the stage
    alignas(16) uint8_t scratch[NX_WMA_BLOCK_STEREO + AV_INPUT_BUFFER_PADDING_SIZE];
};
NxWma s_wma[SND_MAX_VOICES];

unsigned s_nEnded, s_nCut;
unsigned s_nWmaErrors;   // decode errors (the sound goes on with the next packet)
unsigned s_nLoopStops;

Thread s_thread;
bool s_threadRunning;
u64 s_outputSubmitted;
volatile bool s_quit;
AudioOutBuffer s_outBuf[NX_OUT_BUFFERS];
int16_t *s_outData[NX_OUT_BUFFERS];
float s_mix[NX_MIX_FRAMES * 2];

// For the periodic report.
unsigned s_nStartPcm, s_nStartAdpcm, s_nStartWma, s_nRefusedWma, s_nRefusedOther, s_nStarved;
unsigned s_peakRunning;
u64 s_mixTicks, s_reportTick;
char s_lastRefused[64];

struct VoiceLock {
    RMutex *m;
    explicit VoiceLock(int idx) : m(&s_voiceLock[idx]) { rmutexLock(m); }
    ~VoiceLock() { rmutexUnlock(m); }
};

struct CinLock {
    CinLock() { rmutexLock(&s_cinematicLock); }
    ~CinLock() { rmutexUnlock(&s_cinematicLock); }
};

// ---------------------------------------------------------------------------
// MS-ADPCM
// ---------------------------------------------------------------------------
const int kAdaptCoeff1[7] = { 256, 512, 0, 192, 240, 460, 392 };
const int kAdaptCoeff2[7] = { 0, -256, 0, 64, 0, -208, -232 };
const int kAdaptation[16] = { 230, 230, 230, 230, 307, 409, 512, 614,
                              768, 614, 512, 409, 307, 230, 230, 230 };

inline int16_t clamp16(int v)
{
    return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
}

// One block of `channels` interleaved channels into `out` (interleaved).
// Returns the frames decoded (up to 512).
unsigned decodeAdpcmBlock(const uint8_t *in, unsigned channels, int16_t *out)
{
    int pred[2], delta[2], s1[2], s2[2];
    const uint8_t *p = in;
    for (unsigned c = 0; c < channels; ++c)
        pred[c] = p[c] < 7 ? p[c] : 0;
    p += channels;
    for (unsigned c = 0; c < channels; ++c, p += 2)
        delta[c] = (int16_t)(p[0] | (p[1] << 8));
    for (unsigned c = 0; c < channels; ++c, p += 2)
        s1[c] = (int16_t)(p[0] | (p[1] << 8));
    for (unsigned c = 0; c < channels; ++c, p += 2)
        s2[c] = (int16_t)(p[0] | (p[1] << 8));

    // The two header samples come out oldest first.
    for (unsigned c = 0; c < channels; ++c) {
        out[c] = (int16_t)s2[c];
        out[channels + c] = (int16_t)s1[c];
    }
    unsigned frames = 2;
    unsigned nibbles = (NX_ADPCM_BLOCK_BYTES - 7) * 2 * channels;
    unsigned c = 0;
    int16_t *o = out + 2 * channels;
    for (unsigned n = 0; n < nibbles; ++n) {
        int byte = p[n >> 1];
        int nib = (n & 1) ? (byte & 0x0F) : (byte >> 4);
        int signedNib = nib >= 8 ? nib - 16 : nib;
        int predicted = (s1[c] * kAdaptCoeff1[pred[c]] + s2[c] * kAdaptCoeff2[pred[c]]) >> 8;
        int sample = clamp16(predicted + signedNib * delta[c]);
        s2[c] = s1[c];
        s1[c] = sample;
        delta[c] = (delta[c] * kAdaptation[nib]) >> 8;
        if (delta[c] < 16)
            delta[c] = 16;
        *o++ = (int16_t)sample;
        if (++c == channels) {
            c = 0;
            ++frames;
        }
    }
    return frames;
}

unsigned blockBytes(const NxVoice &v)
{
    return NX_ADPCM_BLOCK_BYTES * v.channels;
}

// ---------------------------------------------------------------------------
// Sources: refill the stage with the next decoded frames. False when nothing
// is available (the end of an in-memory sound, or a stream starving).
// ---------------------------------------------------------------------------
// WMA: the next decoded frame into the stage, feeding packets as the decoder
// asks. A looping sound restarts at packet 0 with the decoder flushed; a
// one-shot drains the decoder and ends.
bool refillWma(NxVoice &v)
{
    NxWma &d = s_wma[&v - s_voice];
    if (!d.ctx)
        return false;
    const unsigned blockAlign = v.channels > 1 ? NX_WMA_BLOCK_STEREO : NX_WMA_BLOCK_MONO;
    const unsigned packets = v.dataSize / blockAlign < v.totalUnits ? v.dataSize / blockAlign : v.totalUnits;
    for (int guard = 0; guard < 64; ++guard) {
        // A decoded frame is a whole superframe -- with the bit reservoir about
        // one packet, ~10000 samples for the zombie vocals -- so it is handed
        // out a stage at a time. Keeping only the first 4096 samples of each
        // skipped the rest of the packet: sounds ran fast and short.
        if (d.frameLeft) {
            unsigned n = d.frameLeft < NX_STAGE_FRAMES ? d.frameLeft : NX_STAGE_FRAMES;
            const unsigned at = (unsigned)d.frame->nb_samples - d.frameLeft;
            const bool planar = d.frame->format == AV_SAMPLE_FMT_FLTP;
            if (v.channels == 1) {
                const float *src = (const float *)d.frame->extended_data[0] + at;
                memcpy(v.stageF, src, n * sizeof(float));
            } else if (planar) {
                const float *srcL = (const float *)d.frame->extended_data[0] + at;
                const float *srcR = (const float *)d.frame->extended_data[1] + at;
                float *dst = v.stageF;
                unsigned i = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
                for (; i + 4 <= n; i += 4) {
                    float32x4x2_t pair;
                    pair.val[0] = vld1q_f32(srcL + i);
                    pair.val[1] = vld1q_f32(srcR + i);
                    vst2q_f32(dst + i * 2, pair);
                }
#endif
                for (; i < n; ++i) {
                    dst[i * 2]     = srcL[i];
                    dst[i * 2 + 1] = srcR[i];
                }
            } else {
                const float *src = (const float *)d.frame->extended_data[0] + at * 2;
                memcpy(v.stageF, src, n * 2 * sizeof(float));
            }
            d.frameLeft -= n;
            if (!d.frameLeft)
                av_frame_unref(d.frame);
            v.stageIsFloat = true;
            v.stageFrames = n;
            v.stagePos = 0;
            return true;
        }
        int r = avcodec_receive_frame(d.ctx, d.frame);
        if (r == 0) {
            d.frameLeft = d.frame->nb_samples > 0 ? (unsigned)d.frame->nb_samples : 0;
            if (!d.frameLeft)
                av_frame_unref(d.frame);
            continue;
        }
        if (r == AVERROR_EOF)
            return false;   // drained
        if (r != AVERROR(EAGAIN))
            ++s_nWmaErrors;   // a packet it could not decode: go on with the next one
        if (v.nextUnit >= packets) {
            if (v.looping && packets) {
                avcodec_flush_buffers(d.ctx);
                d.draining = false;
                v.nextUnit = 0;
                continue;
            }
            if (d.draining)
                return false;
            d.draining = true;
            avcodec_send_packet(d.ctx, nullptr);
            continue;
        }
        memcpy(d.scratch, v.data + v.nextUnit * blockAlign, blockAlign);
        memset(d.scratch + blockAlign, 0, AV_INPUT_BUFFER_PADDING_SIZE);
        ++v.nextUnit;
        d.packet->data = d.scratch;
        d.packet->size = (int)blockAlign;
        avcodec_send_packet(d.ctx, d.packet);   // a packet it refuses is skipped
    }
    return false;
}

bool refillRam(NxVoice &v)
{
    if (v.format == SND_ASSET_FORMAT_WMA) {
        // The decoder pads the tail: stop at the asset's frame count.
        if (!v.looping && v.totalFrames && v.framesOut >= v.totalFrames)
            return false;
        return refillWma(v);
    }
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (v.format == SND_ASSET_FORMAT_MSADPCM) {
            unsigned bb = blockBytes(v);
            unsigned first = v.nextUnit * NX_ADPCM_BLOCK_FRAMES;
            if (first < v.totalFrames && (v.nextUnit + 1) * bb <= v.dataSize) {
                unsigned frames = decodeAdpcmBlock(v.data + v.nextUnit * bb, v.channels, v.stage);
                if (frames > v.totalFrames - first)
                    frames = v.totalFrames - first;
                ++v.nextUnit;
                v.stageIsFloat = false;
                v.stageFrames = frames;
                v.stagePos = 0;
                return frames != 0;
            }
        } else {
            unsigned frameBytes = 2 * v.channels;
            unsigned avail = v.dataSize / frameBytes;
            if (avail > v.totalFrames)
                avail = v.totalFrames;
            if (v.nextUnit < avail) {
                unsigned frames = avail - v.nextUnit;
                if (frames > NX_STAGE_FRAMES)
                    frames = NX_STAGE_FRAMES;
                memcpy(v.stage, v.data + v.nextUnit * frameBytes, frames * frameBytes);
                v.nextUnit += frames;
                v.stageIsFloat = false;
                v.stageFrames = frames;
                v.stagePos = 0;
                return true;
            }
        }
        if (!v.looping)
            return false;
        v.nextUnit = 0;   // wrap once, then give up if still empty
    }
    return false;
}

void finishWindow(NxVoice &v)
{
    NxVoice::Window &w = v.queue[v.queueHead];
    v.windowDone[w.index] = true;
    v.queueHead = (v.queueHead + 1) % 2;
    --v.queueCount;
}

bool refillStream(NxVoice &v)
{
    if (!v.looping && v.totalFrames && v.framesOut >= v.totalFrames) {
        while (v.queueCount)
            finishWindow(v);
        return false;
    }
    while (v.queueCount) {
        NxVoice::Window &w = v.queue[v.queueHead];
        unsigned left = w.size - w.offset;
        if (v.format == SND_ASSET_FORMAT_MSADPCM) {
            unsigned bb = blockBytes(v);
            if (left >= bb) {
                v.stageIsFloat = false;
                v.stageFrames = decodeAdpcmBlock(w.data + w.offset, v.channels, v.stage);
                w.offset += bb;
                v.stagePos = 0;
                return true;
            }
        } else {
            unsigned frameBytes = 2 * v.channels;
            unsigned frames = left / frameBytes;
            if (frames) {
                if (frames > NX_STAGE_FRAMES)
                    frames = NX_STAGE_FRAMES;
                memcpy(v.stage, w.data + w.offset, frames * frameBytes);
                w.offset += frames * frameBytes;
                v.stageIsFloat = false;
                v.stageFrames = frames;
                v.stagePos = 0;
                return true;
            }
        }
        finishWindow(v);
    }
    return false;
}

bool readFrame(NxVoice &v, float out[2])
{
    for (;;) {
        if (v.stagePos >= v.stageFrames) {
            bool ok = v.stream ? refillStream(v) : refillRam(v);
            if (!ok || !v.stageFrames)
                return false;
        }
        if (!v.skipFrames)
            break;
        unsigned avail = v.stageFrames - v.stagePos;
        unsigned drop = v.skipFrames < avail ? v.skipFrames : avail;
        v.stagePos += drop;
        v.framesOut += drop;
        v.skipFrames -= drop;
    }
    if (v.stageIsFloat) {
        const float *f = v.stageF + v.stagePos * v.channels;
        out[0] = f[0];
        out[1] = v.channels > 1 ? f[1] : out[0];
    } else {
        const int16_t *f = v.stage + v.stagePos * v.channels;
        out[0] = f[0] * (1.0f / 32768.0f);
        out[1] = v.channels > 1 ? f[1] * (1.0f / 32768.0f) : out[0];
    }
    ++v.stagePos;
    ++v.framesOut;
    return true;
}

static inline void mixUnityStageFloatMono(float *dst, const float *src, unsigned count, float g00, float g01)
{
    unsigned k = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vg00 = vdupq_n_f32(g00);
    const float32x4_t vg01 = vdupq_n_f32(g01);
    for (; k + 4 <= count; k += 4) {
        const float32x4_t s = vld1q_f32(src + k);
        float32x4x2_t acc = vld2q_f32(dst + k * 2);
        acc.val[0] = vfmaq_f32(acc.val[0], s, vg00);
        acc.val[1] = vfmaq_f32(acc.val[1], s, vg01);
        vst2q_f32(dst + k * 2, acc);
    }
#endif
    for (; k < count; ++k) {
        const float a = src[k];
        dst[2 * k]     += a * g00;
        dst[2 * k + 1] += a * g01;
    }
}

static inline void mixUnityStageFloatStereo(float *dst, const float *src, unsigned count, float g00, float g01, float g10, float g11)
{
    unsigned k = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vg00 = vdupq_n_f32(g00);
    const float32x4_t vg01 = vdupq_n_f32(g01);
    const float32x4_t vg10 = vdupq_n_f32(g10);
    const float32x4_t vg11 = vdupq_n_f32(g11);
    for (; k + 4 <= count; k += 4) {
        const float32x4x2_t s = vld2q_f32(src + k * 2);
        float32x4x2_t acc = vld2q_f32(dst + k * 2);
        acc.val[0] = vfmaq_f32(vfmaq_f32(acc.val[0], s.val[0], vg00), s.val[1], vg10);
        acc.val[1] = vfmaq_f32(vfmaq_f32(acc.val[1], s.val[0], vg01), s.val[1], vg11);
        vst2q_f32(dst + k * 2, acc);
    }
#endif
    for (; k < count; ++k) {
        const float a = src[2 * k];
        const float b = src[2 * k + 1];
        dst[2 * k]     += a * g00 + b * g10;
        dst[2 * k + 1] += a * g01 + b * g11;
    }
}

static inline void mixUnityStageS16Mono(float *dst, const int16_t *src, unsigned count, float g00, float g01)
{
    const float s00 = g00 * (1.0f / 32768.0f);
    const float s01 = g01 * (1.0f / 32768.0f);
    unsigned k = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vg00 = vdupq_n_f32(s00);
    const float32x4_t vg01 = vdupq_n_f32(s01);
    for (; k + 4 <= count; k += 4) {
        const float32x4_t s = vcvtq_f32_s32(vmovl_s16(vld1_s16(src + k)));
        float32x4x2_t acc = vld2q_f32(dst + k * 2);
        acc.val[0] = vfmaq_f32(acc.val[0], s, vg00);
        acc.val[1] = vfmaq_f32(acc.val[1], s, vg01);
        vst2q_f32(dst + k * 2, acc);
    }
#endif
    for (; k < count; ++k) {
        const float a = (float)src[k];
        dst[2 * k]     += a * s00;
        dst[2 * k + 1] += a * s01;
    }
}

static inline void mixUnityStageS16Stereo(float *dst, const int16_t *src, unsigned count, float g00, float g01, float g10, float g11)
{
    const float s00 = g00 * (1.0f / 32768.0f);
    const float s01 = g01 * (1.0f / 32768.0f);
    const float s10 = g10 * (1.0f / 32768.0f);
    const float s11 = g11 * (1.0f / 32768.0f);
    unsigned k = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vg00 = vdupq_n_f32(s00);
    const float32x4_t vg01 = vdupq_n_f32(s01);
    const float32x4_t vg10 = vdupq_n_f32(s10);
    const float32x4_t vg11 = vdupq_n_f32(s11);
    for (; k + 4 <= count; k += 4) {
        const int16x4x2_t raw = vld2_s16(src + k * 2);
        const float32x4_t a = vcvtq_f32_s32(vmovl_s16(raw.val[0]));
        const float32x4_t b = vcvtq_f32_s32(vmovl_s16(raw.val[1]));
        float32x4x2_t acc = vld2q_f32(dst + k * 2);
        acc.val[0] = vfmaq_f32(vfmaq_f32(acc.val[0], a, vg00), b, vg10);
        acc.val[1] = vfmaq_f32(vfmaq_f32(acc.val[1], a, vg01), b, vg11);
        vst2q_f32(dst + k * 2, acc);
    }
#endif
    for (; k < count; ++k) {
        const float a = (float)src[2 * k];
        const float b = (float)src[2 * k + 1];
        dst[2 * k]     += a * s00 + b * s10;
        dst[2 * k + 1] += a * s01 + b * s11;
    }
}

// Mixes one running voice into s_mix.
void mixVoice(NxVoice &v)
{
    const float step = (float)v.rate * v.pitch / (float)NX_SND_RATE;
    if (!v.primed) {
        if (!readFrame(v, v.cur)) {
            if (!v.stream)
                v.finished = true;
            else
                ++s_nStarved;
            return;
        }
        if (!readFrame(v, v.next)) {
            v.next[0] = v.cur[0];
            v.next[1] = v.cur[1];
        }
        v.frac = 0.0f;
        v.primed = true;
    }
    const float g00 = v.gain[0][0], g01 = v.gain[0][1];
    const float g10 = v.gain[1][0], g11 = v.gain[1][1];
    const bool stereo = v.channels > 1;
    const bool silent = (g00 == 0.0f && g01 == 0.0f && (!stereo || (g10 == 0.0f && g11 == 0.0f)));
    unsigned i = 0;

    // Zero-gain fast-skip: advance timeline, stagePos, cur/next, and EOF identically
    // without doing any sample multiply/add into s_mix.
    if (silent) {
        for (; i < NX_MIX_FRAMES; ++i) {
            v.frac += step;
            bool dry = false;
            while (v.frac >= 1.0f) {
                v.frac -= 1.0f;
                v.cur[0] = v.next[0];
                v.cur[1] = v.next[1];
                if (!readFrame(v, v.next)) {
                    dry = true;
                    break;
                }
            }
            if (dry) {
                ++i;
                if (!v.stream)
                    v.finished = true;
                else
                    __atomic_fetch_add(&s_nStarved, 1u, __ATOMIC_RELAXED);
                v.primed = false;
                break;
            }
        }
        v.samplesPlayed += i;
        return;
    }

    // Fast path for unity-pitch 48 kHz voices (the majority of loaded & streamed sounds):
    // consumes contiguous stage slices directly with NEON FMA while keeping v.cur/v.next
    // bit-identical to the scalar resampler at every stage boundary.
    if (fabsf(step - 1.0f) < 1e-6f && v.frac == 0.0f) {
        while (i < NX_MIX_FRAMES) {
            const unsigned avail = (v.skipFrames == 0 && v.stagePos < v.stageFrames) ? (v.stageFrames - v.stagePos) : 0;
            const unsigned rem = NX_MIX_FRAMES - i;
            if (avail >= 4 && rem >= 4) {
                const unsigned chunk = rem < avail ? rem : avail;
                if (stereo) {
                    s_mix[2 * i]     += v.cur[0] * g00 + v.cur[1] * g10;
                    s_mix[2 * i + 1] += v.cur[0] * g01 + v.cur[1] * g11;
                    s_mix[2 * i + 2] += v.next[0] * g00 + v.next[1] * g10;
                    s_mix[2 * i + 3] += v.next[0] * g01 + v.next[1] * g11;
                    if (v.stageIsFloat) {
                        const float *src = v.stageF + v.stagePos * 2;
                        mixUnityStageFloatStereo(s_mix + 2 * (i + 2), src, chunk - 2, g00, g01, g10, g11);
                        v.cur[0]  = src[2 * (chunk - 2)];
                        v.cur[1]  = src[2 * (chunk - 2) + 1];
                        v.next[0] = src[2 * (chunk - 1)];
                        v.next[1] = src[2 * (chunk - 1) + 1];
                    } else {
                        const int16_t *src = v.stage + v.stagePos * 2;
                        mixUnityStageS16Stereo(s_mix + 2 * (i + 2), src, chunk - 2, g00, g01, g10, g11);
                        v.cur[0]  = src[2 * (chunk - 2)] * (1.0f / 32768.0f);
                        v.cur[1]  = src[2 * (chunk - 2) + 1] * (1.0f / 32768.0f);
                        v.next[0] = src[2 * (chunk - 1)] * (1.0f / 32768.0f);
                        v.next[1] = src[2 * (chunk - 1) + 1] * (1.0f / 32768.0f);
                    }
                } else {
                    s_mix[2 * i]     += v.cur[0] * g00;
                    s_mix[2 * i + 1] += v.cur[0] * g01;
                    s_mix[2 * i + 2] += v.next[0] * g00;
                    s_mix[2 * i + 3] += v.next[0] * g01;
                    if (v.stageIsFloat) {
                        const float *src = v.stageF + v.stagePos;
                        mixUnityStageFloatMono(s_mix + 2 * (i + 2), src, chunk - 2, g00, g01);
                        v.cur[0]  = v.cur[1]  = src[chunk - 2];
                        v.next[0] = v.next[1] = src[chunk - 1];
                    } else {
                        const int16_t *src = v.stage + v.stagePos;
                        mixUnityStageS16Mono(s_mix + 2 * (i + 2), src, chunk - 2, g00, g01);
                        v.cur[0]  = v.cur[1]  = src[chunk - 2] * (1.0f / 32768.0f);
                        v.next[0] = v.next[1] = src[chunk - 1] * (1.0f / 32768.0f);
                    }
                }
                v.stagePos += chunk;
                v.framesOut += chunk;
                i += chunk;
                continue;
            }
            if (stereo) {
                s_mix[2 * i]     += v.cur[0] * g00 + v.cur[1] * g10;
                s_mix[2 * i + 1] += v.cur[0] * g01 + v.cur[1] * g11;
            } else {
                s_mix[2 * i]     += v.cur[0] * g00;
                s_mix[2 * i + 1] += v.cur[0] * g01;
            }
            v.cur[0] = v.next[0];
            v.cur[1] = v.next[1];
            ++i;
            if (!readFrame(v, v.next)) {
                if (!v.stream)
                    v.finished = true;
                else
                    ++s_nStarved;
                v.primed = false;
                break;
            }
        }
        v.samplesPlayed += i;
        return;
    }

    if (stereo) {
        const bool isFloat = v.stageIsFloat;
        for (; i < NX_MIX_FRAMES; ++i) {
            const float a = v.cur[0] + (v.next[0] - v.cur[0]) * v.frac;
            const float b = v.cur[1] + (v.next[1] - v.cur[1]) * v.frac;
            s_mix[2 * i]     += a * g00 + b * g10;
            s_mix[2 * i + 1] += a * g01 + b * g11;
            v.frac += step;
            bool dry = false;
            while (v.frac >= 1.0f) {
                v.frac -= 1.0f;
                v.cur[0] = v.next[0];
                v.cur[1] = v.next[1];
                if (v.skipFrames == 0 && v.stagePos < v.stageFrames) {
                    if (isFloat) {
                        const float *f = v.stageF + v.stagePos * 2;
                        v.next[0] = f[0];
                        v.next[1] = f[1];
                    } else {
                        const int16_t *f = v.stage + v.stagePos * 2;
                        v.next[0] = f[0] * (1.0f / 32768.0f);
                        v.next[1] = f[1] * (1.0f / 32768.0f);
                    }
                    ++v.stagePos;
                    ++v.framesOut;
                } else if (!readFrame(v, v.next)) {
                    dry = true;
                    break;
                }
            }
            if (dry) {
                ++i;
                if (!v.stream)
                    v.finished = true;
                else
                    __atomic_fetch_add(&s_nStarved, 1u, __ATOMIC_RELAXED);
                v.primed = false;
                break;
            }
        }
    } else {
        const bool isFloat = v.stageIsFloat;
        for (; i < NX_MIX_FRAMES; ++i) {
            const float a = v.cur[0] + (v.next[0] - v.cur[0]) * v.frac;
            s_mix[2 * i]     += a * g00;
            s_mix[2 * i + 1] += a * g01;
            v.frac += step;
            bool dry = false;
            while (v.frac >= 1.0f) {
                v.frac -= 1.0f;
                v.cur[0] = v.next[0];
                v.cur[1] = v.next[1];
                if (v.skipFrames == 0 && v.stagePos < v.stageFrames) {
                    const float s = isFloat ? v.stageF[v.stagePos] : (v.stage[v.stagePos] * (1.0f / 32768.0f));
                    v.next[0] = v.next[1] = s;
                    ++v.stagePos;
                    ++v.framesOut;
                } else if (!readFrame(v, v.next)) {
                    dry = true;
                    break;
                }
            }
            if (dry) {
                ++i;
                if (!v.stream)
                    v.finished = true;
                else
                    __atomic_fetch_add(&s_nStarved, 1u, __ATOMIC_RELAXED);
                v.primed = false;
                break;
            }
        }
    }
    v.samplesPlayed += i;
}

void mixInto(int16_t *out)
{
    u64 t0 = armGetSystemTick();
    memset(s_mix, 0, sizeof(s_mix));
    unsigned running = 0;
    for (int idx = 0; idx < SND_MAX_VOICES; ++idx) {
        VoiceLock lock(idx);
        NxVoice &v = s_voice[idx];
        if (!v.active || !v.running || v.finished)
            continue;
        ++running;
        mixVoice(v);
    }
#ifdef KISAK_SP
    if (G_ZMSaverAudioMuted_SP())
        memset(s_mix, 0, sizeof(s_mix));
#endif
    if (__atomic_load_n(&s_cinematicAudio, __ATOMIC_RELAXED) && Sys_BinkHasFocus())
    {
        unsigned queued = (NX_OUT_BUFFERS - 1) * NX_MIX_FRAMES;
        u64 played;
        if (hosversionAtLeast(4, 0, 0) && R_SUCCEEDED(audoutGetAudioOutPlayedSampleCount(&played)))
        {
            const u64 pending = s_outputSubmitted > played ? s_outputSubmitted - played : 0;
            if (pending <= NX_OUT_BUFFERS * NX_MIX_FRAMES)
                queued = unsigned(pending);
        }
        CinLock lock;
        if (s_cinematicAudio)
            s_cinematicAudio->mix(s_mix, NX_MIX_FRAMES, queued, Sys_BinkTimeUs());
    }
    if (running > s_peakRunning)
        s_peakRunning = running;
    unsigned i = 0;
#if defined(__aarch64__) && !defined(_MSC_VER)
    const float32x4_t vScale = vdupq_n_f32(32767.0f);
    const float32x4_t vMin = vdupq_n_f32(-32768.0f);
    const float32x4_t vMax = vdupq_n_f32(32767.0f);
    for (; i + 8 <= NX_MIX_FRAMES * 2; i += 8) {
        const float32x4_t loF = vmaxq_f32(vminq_f32(vmulq_f32(vld1q_f32(s_mix + i), vScale), vMax), vMin);
        const float32x4_t hiF = vmaxq_f32(vminq_f32(vmulq_f32(vld1q_f32(s_mix + i + 4), vScale), vMax), vMin);
        const int16x4_t lo16 = vqmovn_s32(vcvtq_s32_f32(loF));
        const int16x4_t hi16 = vqmovn_s32(vcvtq_s32_f32(hiF));
        vst1q_s16(out + i, vcombine_s16(lo16, hi16));
    }
#endif
    for (; i < NX_MIX_FRAMES * 2; ++i)
        out[i] = clamp16((int)(s_mix[i] * 32767.0f));
    s_mixTicks += armGetSystemTick() - t0;
}

void mixerThread(void *)
{
    while (!s_quit) {
        AudioOutBuffer *released = nullptr;
        u32 count = 0;
        if (R_FAILED(audoutWaitPlayFinish(&released, &count, 100000000ull)) || !released)
            continue;
        mixInto((int16_t *)released->buffer);
        released->data_size = NX_OUT_BYTES;
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(released)))
            s_outputSubmitted += NX_MIX_FRAMES;
    }
}

bool startOutput()
{
    if (R_FAILED(audoutInitialize()))
        return false;
    if (R_FAILED(audoutStartAudioOut())) {
        audoutExit();
        return false;
    }
    s_outputSubmitted = 0;
    for (int i = 0; i < NX_OUT_BUFFERS; ++i) {
        s_outData[i] = (int16_t *)memalign(0x1000, NX_OUT_BYTES);
        memset(s_outData[i], 0, NX_OUT_BYTES);
        s_outBuf[i].next = nullptr;
        s_outBuf[i].buffer = s_outData[i];
        s_outBuf[i].buffer_size = NX_OUT_BYTES;
        s_outBuf[i].data_size = NX_OUT_BYTES;
        s_outBuf[i].data_offset = 0;
        if (R_SUCCEEDED(audoutAppendAudioOutBuffer(&s_outBuf[i])))
            s_outputSubmitted += NX_MIX_FRAMES;
    }
    s_quit = false;
    // Well above the main thread (0x2C) so a long frame does not starve audio,
    // preferring core 2 on Switch 1 (mask 0x7) so audio does not preempt Main on core 0.
    if (R_FAILED(threadCreate(&s_thread, mixerThread, nullptr, nullptr, 0x10000, 0x29, -2))) {
        audoutStopAudioOut();
        audoutExit();
        return false;
    }
#ifndef KISAK_NX2
    svcSetThreadCoreMask(s_thread.handle, 2, 0x7);
#endif
    if (R_FAILED(threadStart(&s_thread))) {
        threadClose(&s_thread);
        audoutStopAudioOut();
        audoutExit();
        return false;
    }
    s_threadRunning = true;
    return true;
}

// ---------------------------------------------------------------------------
// The engine side, after snd_driver_xaudio2.cpp
// ---------------------------------------------------------------------------
void noteRefused(const snd_alias_t *alias, snd_asset_format format)
{
    if (format == SND_ASSET_FORMAT_WMA)
        ++s_nRefusedWma;
    else
        ++s_nRefusedOther;
    if (alias && alias->name)
        I_strncpyz(s_lastRefused, alias->name, sizeof(s_lastRefused));
}

// iSND_CreateVoice: the voice exists and, for an in-memory sound, holds its
// data. Returns false for a format this driver cannot play.
// The slot's WMA decoder, ready for this sound: reused and flushed when the
// rate and channels match, else made anew. Called with the lock held.
bool openWma(int voiceIndex, const snd_asset *snd)
{
    NxWma &d = s_wma[voiceIndex];
    if (d.ctx && (d.rate != snd->frame_rate || d.channels != snd->channel_count))
        avcodec_free_context(&d.ctx);
    if (!d.ctx) {
        // FFmpeg logs to stderr: "Could not update timestamps for skipped
        // samples" came ~670 times a session (we do not use its timestamps).
        static bool s_avLogQuiet;
        if (!s_avLogQuiet) {
            av_log_set_level(AV_LOG_ERROR);
            s_avLogQuiet = true;
        }
        AVCodecContext *ctx = avcodec_alloc_context3(&ff_wmav2_decoder);
        if (!ctx)
            return false;
        ctx->sample_rate = (int)snd->frame_rate;
        av_channel_layout_default(&ctx->ch_layout, (int)snd->channel_count);
        ctx->bit_rate = 6000 * 8 * (int64_t)snd->channel_count;   // nAvgBytesPerSec in the PC driver
        ctx->block_align = snd->channel_count > 1 ? NX_WMA_BLOCK_STEREO : NX_WMA_BLOCK_MONO;
        ctx->thread_count = 1;
        ctx->extradata = (uint8_t *)av_mallocz(6 + AV_INPUT_BUFFER_PADDING_SIZE);
        if (ctx->extradata) {
            ctx->extradata_size = 6;
            ctx->extradata[4] = 31;   // as FFmpeg's xwma demuxer: exp VLC, bit reservoir, variable blocks
        }
        if (avcodec_open2(ctx, &ff_wmav2_decoder, nullptr) < 0) {
            avcodec_free_context(&ctx);
            return false;
        }
        d.ctx = ctx;
        d.rate = snd->frame_rate;
        d.channels = snd->channel_count;
    } else {
        avcodec_flush_buffers(d.ctx);
    }
    if (!d.frame)
        d.frame = av_frame_alloc();
    if (!d.packet)
        d.packet = av_packet_alloc();
    d.draining = false;
    if (d.frameLeft && d.frame)
        av_frame_unref(d.frame);   // what the slot's previous sound left undelivered
    d.frameLeft = 0;
    return d.frame && d.packet;
}

// alias: the one being started. For an in-memory sound g_snd.voice[i].alias is
// not set yet here (SND_SetVoiceStartInfo comes after).
bool createVoice(int voiceIndex, const snd_alias_t *alias, const snd_asset *snd, bool isLooping)
{
    const bool stream = SND_IsStream(voiceIndex);
    const bool wma = snd->format == SND_ASSET_FORMAT_WMA && !stream && snd->seek_table_count;
    bool ok = (snd->format == SND_ASSET_FORMAT_PCMS16 || snd->format == SND_ASSET_FORMAT_MSADPCM || wma)
           && (snd->channel_count == 1 || snd->channel_count == 2) && snd->frame_rate;
    // Quiesce this voice slot first so openWma() can run completely unlocked
    // without blocking the mixer thread on other voices.
    {
        VoiceLock lock(voiceIndex);
        s_voice[voiceIndex].active = false;
        s_voice[voiceIndex].running = false;
    }
    if (ok && wma && !openWma(voiceIndex, snd))
        ok = false;
    if (!ok) {
        noteRefused(alias, snd->format);
        return false;
    }
    VoiceLock lock(voiceIndex);
    NxVoice &v = s_voice[voiceIndex];
    memset(&v, 0, offsetof(NxVoice, stage));
    v.totalUnits = wma ? snd->seek_table_count : 0;
    v.active = true;
    v.stream = stream;
    v.looping = isLooping;
    v.format = snd->format;
    v.channels = snd->channel_count;
    v.rate = snd->frame_rate;
    v.totalFrames = snd->frame_count;
    v.pitch = 1.0f;
    if (!v.stream) {
        v.data = (const uint8_t *)snd->data;
        v.dataSize = snd->data_size;
    }
    if (snd->format == SND_ASSET_FORMAT_MSADPCM)
        __atomic_fetch_add(&s_nStartAdpcm, 1u, __ATOMIC_RELAXED);
    else if (wma)
        __atomic_fetch_add(&s_nStartWma, 1u, __ATOMIC_RELAXED);
    else
        __atomic_fetch_add(&s_nStartPcm, 1u, __ATOMIC_RELAXED);
    return true;
}

unsigned buffersQueued(const NxVoice &v)
{
    if (v.stream)
        return (unsigned)v.queueCount;
    return v.finished ? 0 : 1;
}

void releaseDoneWindows(int voiceIndex)
{
    NxVoice &v = s_voice[voiceIndex];
    for (int i = 0; i < 2; ++i) {
        if (v.windowDone[i] && v.windows[i]) {
            char *w = v.windows[i];
            v.windows[i] = nullptr;
            v.windowDone[i] = false;
            Snd_StreamReleaseWindow(voiceIndex, w);
        }
    }
}

void channelError(int voiceIndex)
{
    const snd_alias_t *alias = g_snd.voice[voiceIndex].alias;
    SND_LengthNotify(voiceIndex, 0);
    SND_StopVoice(voiceIndex);
    if (alias && alias->soundFile)
        alias->soundFile->exists = 0;
}

struct TimeshiftPlan {
    bool finished;
    unsigned skipFrames;
    unsigned alignedFrames;
    unsigned block;
    unsigned intraSkip;
    unsigned byteSkip;
    int appliedMs;
};

TimeshiftPlan planTimeshift(const snd_asset *snd, bool isLooping, int timeshiftMs)
{
    TimeshiftPlan plan{};
    if (timeshiftMs <= 0 || !snd || !snd->frame_rate)
        return plan;
    uint64_t frames = ((uint64_t)(unsigned)timeshiftMs * snd->frame_rate) / 1000ull;
    if (snd->frame_count) {
        if (isLooping)
            frames %= snd->frame_count;
        else if (frames >= snd->frame_count) {
            plan.finished = true;
            return plan;
        }
    }
    plan.skipFrames = (unsigned)frames;
    plan.appliedMs = (int)(1000ull * plan.skipFrames / snd->frame_rate);
    if (snd->format == SND_ASSET_FORMAT_MSADPCM) {
        plan.block = plan.skipFrames / NX_ADPCM_BLOCK_FRAMES;
        plan.alignedFrames = plan.block * NX_ADPCM_BLOCK_FRAMES;
        plan.intraSkip = plan.skipFrames - plan.alignedFrames;
        plan.byteSkip = plan.block * (NX_ADPCM_BLOCK_BYTES * snd->channel_count);
    } else if (snd->format == SND_ASSET_FORMAT_PCMS16) {
        plan.alignedFrames = plan.skipFrames;
        plan.byteSkip = plan.skipFrames * (2u * snd->channel_count);
    } else {
        plan.intraSkip = plan.skipFrames;
    }
    return plan;
}

void updateStreamVoice(int voiceIndex)
{
    NxVoice &v = s_voice[voiceIndex];
    releaseDoneWindows(voiceIndex);

    snd_stream_status status = Snd_StreamStatus(voiceIndex);
    if (!status || status == SND_STREAM_STARVING || !Snd_StreamGetHeader(voiceIndex))
        return;
    if (status == SND_STREAM_ERROR) {
        channelError(voiceIndex);
        return;
    }
    if (!v.active) {
        if (status != SND_STREAM_OK)
            return;
        const snd_asset *header = Snd_StreamGetHeader(voiceIndex);
        bool isLooping = (g_snd.voice[voiceIndex].alias->flags & 1) != 0;
        const TimeshiftPlan plan = planTimeshift(header, isLooping, s_pendingTimeshift[voiceIndex]);
        s_pendingTimeshift[voiceIndex] = 0;
        if (plan.finished) {
            SND_StopVoice(voiceIndex);
            return;
        }
        if (!createVoice(voiceIndex, g_snd.voice[voiceIndex].alias, header, isLooping)) {
            channelError(voiceIndex);
            return;
        }
        if (plan.byteSkip)
            Snd_StreamSeek(voiceIndex, plan.byteSkip);
        if (plan.skipFrames) {
            v.framesOut = plan.alignedFrames;
            v.skipFrames = plan.intraSkip;
        }
        unsigned lengthMS = (unsigned)(1000ull * header->frame_count / header->frame_rate);
        SND_SetSoundFileVoiceInfo(voiceIndex, header->channel_count, header->frame_rate, lengthMS, plan.appliedMs, SFLS_LOADED);
        if (plan.appliedMs)
            g_snd.voice[voiceIndex].startTime = g_snd.time + g_snd.voice[voiceIndex].startDelay - plan.appliedMs;
        SND_UpdateVoice(&g_snd.voice[voiceIndex], 0.0f);
    }
    while (Snd_StreamGetFreeWindows(voiceIndex)) {
        if (v.queueCount >= 2)
            break;
        unsigned size = 0, position = 0;
        char *data = nullptr;
        status = Snd_StreamAcquireWindow(voiceIndex, &size, &position, &data);
        switch (status) {
        case SND_STREAM_OK: {
            int index = (int)(v.submitted % 2);
            ++v.submitted;
            v.windows[index] = data;
            v.windowDone[index] = false;
            NxVoice::Window &w = v.queue[(v.queueHead + v.queueCount) % 2];
            w.data = (const uint8_t *)data;
            w.size = size;
            w.offset = 0;
            w.index = index;
            ++v.queueCount;
            break;
        }
        case SND_STREAM_STARVING:
            return;
        case SND_STREAM_EOF:
            if (!v.queueCount)
                SND_StopVoice(voiceIndex);
            return;
        case SND_STREAM_ERROR:
            channelError(voiceIndex);
            return;
        default:
            return;
        }
    }
}

int startAliasStream(SndStartAliasInfo *startAliasInfo, unsigned int voiceIndex)
{
    const snd_alias_t *alias = startAliasInfo->alias;
    char filename[260];
    SND_AliasGetFileName(alias, filename, 256);
    if (!alias->soundFile->exists) {
        Com_PrintError(1, "Tried to play streamed sound '%s' from alias '%s', but it was not found at load time.\n",
                       filename, alias->name);
        return SND_SetPlaybackIdNotPlayed(voiceIndex);
    }
    unsigned primeSize = 0;
    char *primeData = nullptr;
    if ((alias->flags & 0xC000) >> 14 == 3 && alias->soundFile->u.streamSnd->primeSnd) {
        primeData = alias->soundFile->u.streamSnd->primeSnd->buffer;
        primeSize = alias->soundFile->u.streamSnd->primeSnd->size;
    }
    Snd_StreamOpen(voiceIndex, filename, (alias->flags & 1) != 0, primeSize, primeData);
    s_pendingTimeshift[voiceIndex] = startAliasInfo->timeshift > 0 ? startAliasInfo->timeshift : 0;
    SND_SetVoiceStartInfo(voiceIndex, startAliasInfo);
    SND_SetSoundFileVoiceInfo(voiceIndex, 0, 0, 0, 0, SFLS_LOADING);
    SD_UpdateVoice(voiceIndex);
    return g_snd.voice[voiceIndex].alias ? startAliasInfo->playbackId : -1;
}

int startAliasRam(SndStartAliasInfo *startAliasInfo, int voiceIndex)
{
    bool isLooping = (startAliasInfo->alias->flags & 1) != 0;
    const snd_asset *snd = &startAliasInfo->alias->soundFile->u.loadSnd->sound;
    const TimeshiftPlan plan = planTimeshift(snd, isLooping, startAliasInfo->timeshift);
    if (plan.finished)
        return -1;
    if (!createVoice(voiceIndex, startAliasInfo->alias, snd, isLooping))
        return -1;
    if (plan.skipFrames) {
        VoiceLock lock(voiceIndex);
        NxVoice &v = s_voice[voiceIndex];
        if (snd->format == SND_ASSET_FORMAT_PCMS16) {
            unsigned avail = v.dataSize / (2u * v.channels);
            unsigned applied = plan.skipFrames < avail ? plan.skipFrames : avail;
            v.nextUnit = applied;
            v.framesOut = applied;
        } else if (snd->format == SND_ASSET_FORMAT_MSADPCM) {
            unsigned bb = blockBytes(v);
            unsigned maxBlocks = bb ? (v.dataSize / bb) : 0;
            unsigned block = plan.block < maxBlocks ? plan.block : maxBlocks;
            v.nextUnit = block;
            v.framesOut = block * NX_ADPCM_BLOCK_FRAMES;
            v.skipFrames = (block == plan.block) ? plan.intraSkip : 0;
        } else {
            v.skipFrames = plan.intraSkip;
        }
    }
    unsigned rate = snd->frame_rate;
    unsigned totalMsec = isLooping ? 0
        : startAliasInfo->startDelay + (unsigned)((double)snd->frame_count * 1000.0 / (double)rate);
    SND_SetSoundFileVoiceInfo(voiceIndex, snd->channel_count, rate, totalMsec, plan.appliedMs, SFLS_LOADED);
    SND_SetVoiceStartInfo(voiceIndex, startAliasInfo);
    if (plan.appliedMs)
        g_snd.voice[voiceIndex].startTime -= plan.appliedMs;
    return startAliasInfo->playbackId;
}

// SDXA2_UpdateVoiceSends, dry path only, folded to stereo.
void updateGains(int voiceIndex)
{
    const snd_voice_t *voice = &g_snd.voice[voiceIndex];
    NxVoice &v = s_voice[voiceIndex];
    unsigned in = voice->pan.input_channel_count;
    unsigned outs = voice->pan.output_channel_count;
    if (in > 2)
        in = 2;
    float gain[2][2] = {};
    for (unsigned j = 0; j < in; ++j) {
        if (outs >= 2) {
            gain[j][0] = (float)Snd_SpeakerMapGetVolume(&voice->pan, j, 0) * voice->dryLevel;
            gain[j][1] = (float)Snd_SpeakerMapGetVolume(&voice->pan, j, 1) * voice->dryLevel;
        } else {
            gain[j][0] = gain[j][1] = (float)Snd_SpeakerMapGetVolume(&voice->pan, j, 0) * voice->dryLevel;
        }
    }
    memcpy(v.gain, gain, sizeof(gain));
}

void report()
{
    u64 now = armGetSystemTick();
    if (!s_reportTick) {
        s_reportTick = now;
        return;
    }
    u64 elapsed = now - s_reportTick;
    if (armTicksToNs(elapsed) < 10000000000ull)
        return;
    const bool telemetry = NxProf_Enabled();
    if (telemetry) {
        printf("[nx-snd] 10 s: started %u pcm, %u adpcm, %u wma; refused %u wma, %u other%s%s%s; "
               "peak %u playing; %u starved; mixer %.1f ms/s\n",
               s_nStartPcm, s_nStartAdpcm, s_nStartWma, s_nRefusedWma, s_nRefusedOther,
               s_lastRefused[0] ? " (last '" : "", s_lastRefused, s_lastRefused[0] ? "')" : "",
               s_peakRunning, s_nStarved,
               armTicksToNs(s_mixTicks) / 1e6 / (armTicksToNs(elapsed) / 1e9));
        printf("[nx-snd]   one-shots: %u played to their end, %u stopped early by the engine\n",
               s_nEnded, s_nCut);
    } else if (s_nRefusedWma || s_nRefusedOther || s_nStarved) {
        printf("[nx-snd] warning: refused %u wma, %u other; %u starved%s%s%s\n",
               s_nRefusedWma, s_nRefusedOther, s_nStarved,
               s_lastRefused[0] ? " (last '" : "", s_lastRefused, s_lastRefused[0] ? "')" : "");
    }
    s_nStartPcm = s_nStartAdpcm = s_nStartWma = s_nRefusedWma = s_nRefusedOther = s_nStarved = 0;
    s_nEnded = s_nCut = 0;
    if (telemetry || s_nWmaErrors)
        printf("[nx-snd]   wma decode errors: %u\n", s_nWmaErrors);
    s_nWmaErrors = 0;
    if (telemetry)
        printf("[nx-snd]   looping voices stopped: %u\n", s_nLoopStops);
    s_nLoopStops = 0;
    s_peakRunning = 0;
    s_mixTicks = 0;
    s_lastRefused[0] = 0;
    s_reportTick = now;
}

} // namespace

bool Snd_AttachCinematicAudio(BinkAudioQueue *audio)
{
    if (!s_threadRunning)
        return false;
    CinLock lock;
    if (s_cinematicAudio)
        return false;
    __atomic_store_n(&s_cinematicAudio, audio, __ATOMIC_RELEASE);
    return true;
}

void Snd_DetachCinematicAudio(BinkAudioQueue *audio)
{
    CinLock lock;
    if (s_cinematicAudio == audio)
        __atomic_store_n(&s_cinematicAudio, (BinkAudioQueue *)nullptr, __ATOMIC_RELEASE);
}

extern "C++" {

bool __cdecl SD_Xaudio2CanInit()
{
    return true;
}

char __cdecl SD_Init()
{
    for (int i = 0; i < SND_MAX_VOICES; ++i)
        rmutexInit(&s_voiceLock[i]);
    rmutexInit(&s_cinematicLock);
    memset(s_voice, 0, sizeof(s_voice));

    // SND_InitMasterVoice: the engine pans for the speakers the device has.
    Snd_SetConfigStringsBySpeakerCount(2);
    for (unsigned index = 0; index < SND_GetSpeakerConfigCount(); ++index) {
        if (Snd_GetSpeakerConfig(index)->speakerCount == 2) {
            Dvar_SetInt((dvar_s *)snd_speakerConfiguration, index);
            break;
        }
    }

    bool out = startOutput();
    printf("[nx-snd] %s\n", out ? "audout up: 48 kHz stereo, software mixer running"
                                : "audout failed to start; sound stays silent");
    return 1;   // see the note at the top: must succeed regardless
}

void SD_Shutdown()
{
    if (s_threadRunning) {
        s_quit = true;
        threadWaitForExit(&s_thread);
        threadClose(&s_thread);
        s_threadRunning = false;
        audoutStopAudioOut();
        audoutExit();
        for (int i = 0; i < NX_OUT_BUFFERS; ++i) {
            free(s_outData[i]);
            s_outData[i] = nullptr;
        }
    }
}

void __cdecl SD_TruncateAudioDeviceNames(Font_s *, float, int) {}

int __cdecl SD_StartAlias(SndStartAliasInfo *startAliasInfo, unsigned int voice)
{
    if (SND_IsStream(voice))
        return startAliasStream(startAliasInfo, voice);
    return startAliasRam(startAliasInfo, (int)voice);
}

void __cdecl SD_StopVoice(int voiceIndex)
{
    VoiceLock lock(voiceIndex);
    NxVoice &v = s_voice[voiceIndex];
    if (v.active && v.looping) {
        ++s_nLoopStops;
    }
    if (v.active) {
        // Ended: the driver ran out of sound. Cut: the engine stopped it early.
        if (v.finished || (v.stream && !v.queueCount))
            ++s_nEnded;
        else if (!v.looping) {
            ++s_nCut;
        }
    }
    v.active = false;
    v.running = false;
    s_pendingTimeshift[voiceIndex] = 0;
    if (SND_IsStream(voiceIndex)) {
        for (int i = 0; i < 2; ++i) {
            if (v.windows[i]) {
                char *w = v.windows[i];
                v.windows[i] = nullptr;
                Snd_StreamReleaseWindow(voiceIndex, w);
            }
            v.windowDone[i] = false;
        }
        v.queueCount = 0;
        if (Snd_StreamStatus(voiceIndex))
            Snd_StreamClose(voiceIndex);
    }
}

void __cdecl SD_UpdateVoice(unsigned int voiceIndex)
{
    VoiceLock lock((int)voiceIndex);
    if (SND_IsStream(voiceIndex)) {
        updateStreamVoice((int)voiceIndex);
        if (!g_snd.voiceAliasHash[voiceIndex])
            return;   // stopped while updating
    }
    snd_voice_t *voice = &g_snd.voice[voiceIndex];
    if (voice->soundFileInfo.loadingState == SFLS_LOADING)
        return;
    NxVoice &v = s_voice[voiceIndex];
    if (!v.active)
        return;
    updateGains((int)voiceIndex);
    unsigned queued = buffersQueued(v);
    if (!voice->startDelay && !v.samplesPlayed && queued && !voice->paused)
        v.running = true;
    if (queued)
        v.pitch = (float)SND_GetPitch(voice);
    else
        SND_StopVoice((int)voiceIndex);
}

void __cdecl SD_PreUpdate()
{
    report();
}

void __cdecl SD_PauseVoice(int voiceIndex)
{
    VoiceLock lock(voiceIndex);
    g_snd.voice[voiceIndex].paused = 1;
    if (g_snd.voice[voiceIndex].soundFileInfo.loadingState != SFLS_LOADING)
        s_voice[voiceIndex].running = false;
}

void __cdecl SD_UnpauseVoice(int voiceIndex)
{
    VoiceLock lock(voiceIndex);
    if (g_snd.voice[voiceIndex].soundFileInfo.loadingState != SFLS_LOADING)
        s_voice[voiceIndex].running = true;
}

} // extern "C++"
