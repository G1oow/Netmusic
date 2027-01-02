#include "audio.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace Netmusic::Audio {

namespace {

template <typename T>
class ComHolder
{
public:
    ComHolder () = default;
    ~ComHolder () { Reset (); }
    ComHolder (const ComHolder&) = delete;
    ComHolder& operator= (const ComHolder&) = delete;

    T* Get () const { return p_; }
    T* operator-> () const { return p_; }
    explicit operator bool () const { return p_ != nullptr; }

    void Reset (T* p = nullptr)
    {
        if (p_)
            p_->Release ();
        p_ = p;
    }
    T** Put ()
    {
        Reset ();
        return &p_;
    }

private:
    T* p_ = nullptr;
};

class CoInitGuard
{
public:
    explicit CoInitGuard (DWORD model)
    {
        initialized_ = SUCCEEDED (CoInitializeEx (nullptr, model));
    }
    ~CoInitGuard ()
    {
        if (initialized_)
            CoUninitialize ();
    }
    CoInitGuard (const CoInitGuard&) = delete;
    CoInitGuard& operator= (const CoInitGuard&) = delete;

private:
    bool initialized_ = false;
};

class MfStartupGuard
{
public:
    MfStartupGuard () { ok_ = SUCCEEDED (MFStartup (MF_VERSION, MFSTARTUP_LITE)); }
    ~MfStartupGuard ()
    {
        if (ok_)
            MFShutdown ();
    }
    bool ok () const { return ok_; }
    MfStartupGuard (const MfStartupGuard&) = delete;
    MfStartupGuard& operator= (const MfStartupGuard&) = delete;

private:
    bool ok_ = false;
};

// Linear-interpolation resampler that keeps only a small carry buffer, so a long track never
// needs a second full-length buffer at the source rate.
class Resampler
{
public:
    Resampler (int srcRate, int dstRate)
        : step_ (dstRate > 0 ? static_cast<double> (srcRate) / static_cast<double> (dstRate) : 1.0)
    {}

    void Append (const float* src, size_t count)
    {
        pending_.insert (pending_.end (), src, src + count);
        const double last = static_cast<double> (pending_.size ()) - 1.0;
        while (pos_ <= last)
        {
            const size_t i = static_cast<size_t> (pos_);
            const float a = pending_[i];
            const float b = (i + 1 < pending_.size ()) ? pending_[i + 1] : a;
            const float frac = static_cast<float> (pos_ - static_cast<double> (i));
            out_.push_back (a + (b - a) * frac);
            pos_ += step_;
        }
        const size_t drop = static_cast<size_t> (std::floor (pos_));
        if (drop > 0 && drop <= pending_.size ())
        {
            pending_.erase (pending_.begin (), pending_.begin () + static_cast<ptrdiff_t> (drop));
            pos_ -= static_cast<double> (drop);
        }
    }

    std::vector<float> out_;

private:
    double step_ = 1.0;
    double pos_ = 0.0;
    std::vector<float> pending_;
};

float SampleToFloat (const BYTE* p, UINT32 bits, bool isFloat)
{
    if (isFloat && bits == 32)
    {
        float f = 0.f;
        std::memcpy (&f, p, sizeof f);
        return f;
    }
    if (bits == 16)
    {
        int16_t s = 0;
        std::memcpy (&s, p, sizeof s);
        return static_cast<float> (s) / 32768.f;
    }
    if (bits == 24)
    {
        const int32_t s = static_cast<int32_t> (p[0]) | (static_cast<int32_t> (p[1]) << 8) |
                          (static_cast<int32_t> (static_cast<int8_t> (p[2])) << 16);
        return static_cast<float> (s) / 8388608.f;
    }
    if (bits == 32)
    {
        int32_t s = 0;
        std::memcpy (&s, p, sizeof s);
        return static_cast<float> (static_cast<double> (s) / 2147483648.0);
    }
    return 0.f;
}

} // namespace

bool DecodeMono (const std::wstring& path, int targetRate, Pcm& out, std::wstring& error,
                 const std::atomic<bool>* cancel)
{
    out = {};
    error.clear ();
    if (path.empty () || targetRate <= 0)
    {
        error = L"无效的音频路径";
        return false;
    }

    CoInitGuard co (COINIT_MULTITHREADED);
    MfStartupGuard mf;
    if (! mf.ok ())
    {
        error = L"Media Foundation 初始化失败（系统缺少媒体组件）";
        return false;
    }

    bool ok = false;
    ComHolder<IMFSourceReader> reader;
    Resampler resampler (44100, targetRate);

    auto fail = [&] (const wchar_t* msg) {
        if (error.empty ())
            error = msg;
        ok = false;
    };

    HRESULT hr = MFCreateSourceReaderFromURL (path.c_str (), nullptr, reader.Put ());
    if (FAILED (hr) || ! reader)
    {
        fail (L"无法打开音频文件（Media Foundation 无法识别该格式）");
    }
    else
    {
        reader->SetStreamSelection (static_cast<DWORD> (MF_SOURCE_READER_ALL_STREAMS), FALSE);
        reader->SetStreamSelection (static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM), TRUE);

        UINT32 nativeRate = 0;
        UINT32 nativeChannels = 0;
        {
            ComHolder<IMFMediaType> nativeType;
            if (SUCCEEDED (reader->GetNativeMediaType (static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0,
                                                       nativeType.Put ())) &&
                nativeType)
            {
                nativeType->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &nativeRate);
                nativeType->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &nativeChannels);
            }
        }
        if (nativeRate == 0)
            nativeRate = 44100;
        if (nativeChannels == 0)
            nativeChannels = 2;

        // Ask the decoder for 16-bit PCM at the file's own rate/channel layout; downmix and
        // resampling happen here so the decoder never has to convert the sample rate.
        ComHolder<IMFMediaType> pcmType;
        if (SUCCEEDED (MFCreateMediaType (pcmType.Put ())) && pcmType)
        {
            pcmType->SetGUID (MF_MT_MAJOR_TYPE, MFMediaType_Audio);
            pcmType->SetGUID (MF_MT_SUBTYPE, MFAudioFormat_PCM);
            pcmType->SetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
            pcmType->SetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, nativeRate);
            pcmType->SetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, nativeChannels);
            pcmType->SetUINT32 (MF_MT_AUDIO_BLOCK_ALIGNMENT, nativeChannels * 2);
            pcmType->SetUINT32 (MF_MT_AUDIO_AVG_BYTES_PER_SECOND, nativeRate * nativeChannels * 2);
            pcmType->SetUINT32 (MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE);
        }
        hr = pcmType ? reader->SetCurrentMediaType (static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM), nullptr,
                                                    pcmType.Get ())
                     : E_FAIL;
        pcmType.Reset ();
        if (FAILED (hr))
        {
            fail (L"音频解码失败（不支持该音频编码）");
        }
        else
        {
            UINT32 bits = 16;
            UINT32 channels = nativeChannels;
            UINT32 rate = nativeRate;
            bool isFloat = false;
            auto refreshType = [&] () {
                ComHolder<IMFMediaType> cur;
                if (SUCCEEDED (reader->GetCurrentMediaType (static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM),
                                                            cur.Put ())) &&
                    cur)
                {
                    GUID sub {};
                    if (SUCCEEDED (cur->GetGUID (MF_MT_SUBTYPE, &sub)))
                        isFloat = sub == MFAudioFormat_Float;
                    cur->GetUINT32 (MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
                    cur->GetUINT32 (MF_MT_AUDIO_NUM_CHANNELS, &channels);
                    cur->GetUINT32 (MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
                }
            };
            refreshType ();
            resampler = Resampler (static_cast<int> (rate > 0 ? rate : nativeRate), targetRate);

            const size_t maxSamples = static_cast<size_t> (targetRate) * 12u * 60u; // first 12 minutes
            std::vector<float> scratch;
            bool fatal = false;
            bool cancelled = false;
            for (;;)
            {
                if (cancel && cancel->load ())
                {
                    cancelled = true;
                    break;
                }
                if (resampler.out_.size () >= maxSamples)
                    break;

                DWORD flags = 0;
                LONGLONG timestamp = 0;
                ComHolder<IMFSample> sample;
                hr = reader->ReadSample (static_cast<DWORD> (MF_SOURCE_READER_FIRST_AUDIO_STREAM), 0, nullptr, &flags,
                                         &timestamp, sample.Put ());
                if (FAILED (hr))
                {
                    fatal = true;
                    break;
                }
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
                    break;
                if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)
                    refreshType ();
                if (! sample)
                    continue;

                ComHolder<IMFMediaBuffer> buffer;
                if (SUCCEEDED (sample->ConvertToContiguousBuffer (buffer.Put ())) && buffer)
                {
                    BYTE* data = nullptr;
                    DWORD length = 0;
                    if (SUCCEEDED (buffer->Lock (&data, nullptr, &length)) && data)
                    {
                        struct UnlockGuard
                        {
                            IMFMediaBuffer* buffer;
                            ~UnlockGuard ()
                            {
                                if (buffer)
                                    buffer->Unlock ();
                            }
                        } unlock {buffer.Get ()};
                        const UINT32 bytesPerSample = bits / 8;
                        const UINT32 frameBytes = bytesPerSample * channels;
                        if (bytesPerSample >= 2 && frameBytes > 0)
                        {
                            const size_t frames = length / frameBytes;
                            scratch.resize (frames);
                            for (size_t i = 0; i < frames; ++i)
                            {
                                const BYTE* base = data + i * frameBytes;
                                float sum = 0.f;
                                for (UINT32 c = 0; c < channels; ++c)
                                    sum += SampleToFloat (base + c * bytesPerSample, bits, isFloat);
                                scratch[i] = sum / static_cast<float> (channels);
                            }
                            if (frames > 0)
                                resampler.Append (scratch.data (), frames);
                        }
                    }
                }
            }
            if (cancelled)
                fail (L"已取消");
            else if (fatal)
                fail (L"音频解码失败");
            else if (resampler.out_.empty ())
                fail (L"音频流为空");
            else
                ok = true;
        }
    }

    if (ok)
    {
        out.mono = std::move (resampler.out_);
        out.sampleRate = targetRate;
    }
    return ok;
}

} // namespace Netmusic::Audio
