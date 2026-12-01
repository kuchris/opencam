#include "MediaSource.h"

#include "Camera.h"
#include "Nv12.h"
#include "PhoneFrames.h"

#include <mfapi.h>
#include <mferror.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl.h>

#include <array>
#include <chrono>
#include <mutex>

namespace opencam
{
namespace
{
using namespace Microsoft::WRL;
using Clock = std::chrono::steady_clock;
constexpr DWORD streamId = 0;

HRESULT DescribeStream(IMFAttributes* attributes)
{
    RETURN_IF_FAILED(attributes->SetGUID(MF_DEVICESTREAM_STREAM_CATEGORY, PINNAME_VIDEO_CAPTURE));
    RETURN_IF_FAILED(attributes->SetUINT32(MF_DEVICESTREAM_STREAM_ID, streamId));
    RETURN_IF_FAILED(attributes->SetUINT32(MF_DEVICESTREAM_FRAMESERVER_SHARED, TRUE));
    return attributes->SetUINT32(MF_DEVICESTREAM_ATTRIBUTE_FRAMESOURCE_TYPES, MFFrameSourceTypes_Color);
}

HRESULT DescribeVideo(IMFMediaType* type, const VideoFormat& format)
{
    const auto [width, height, framesPerSecond] = format;
    RETURN_IF_FAILED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video));
    RETURN_IF_FAILED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES, TRUE));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_SAMPLE_SIZE, width * height * 3 / 2));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_DEFAULT_STRIDE, width));
    RETURN_IF_FAILED(type->SetUINT32(MF_MT_AVG_BITRATE, width * height * 12 * framesPerSecond));
    RETURN_IF_FAILED(MFSetAttributeSize(type, MF_MT_FRAME_SIZE, width, height));
    RETURN_IF_FAILED(MFSetAttributeRatio(type, MF_MT_FRAME_RATE, framesPerSecond, 1));
    return MFSetAttributeRatio(type, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
}

HRESULT MakeSample(const VideoFormat& format, DWORD markerX, PhoneFrames& phone, IUnknown* token, IMFSample** result)
{
    const auto [width, height, framesPerSecond] = format;
    ComPtr<IMFMediaBuffer> buffer;
    RETURN_IF_FAILED(MFCreate2DMediaBuffer(width, height, MFVideoFormat_NV12.Data1, FALSE, &buffer));
    ComPtr<IMF2DBuffer> twoDimensionalBuffer;
    RETURN_IF_FAILED(buffer.As(&twoDimensionalBuffer));
    BYTE* pixels = nullptr;
    LONG stride = 0;
    RETURN_IF_FAILED(twoDimensionalBuffer->Lock2D(&pixels, &stride));
    if (const BYTE* phonePixels = phone.Read())
        CopyPhoneFrame(phonePixels, phone.Width(), phone.Height(), pixels, stride, width, height);
    else
        DrawTestFrame(pixels, stride, width, height, markerX);
    RETURN_IF_FAILED(twoDimensionalBuffer->Unlock2D());
    RETURN_IF_FAILED(buffer->SetCurrentLength(Nv12Bytes(width, height)));

    ComPtr<IMFSample> sample;
    RETURN_IF_FAILED(MFCreateSample(&sample));
    RETURN_IF_FAILED(sample->AddBuffer(buffer.Get()));
    RETURN_IF_FAILED(sample->SetSampleTime(MFGetSystemTime()));
    RETURN_IF_FAILED(sample->SetSampleDuration(10'000'000 / framesPerSecond));
    if (token) RETURN_IF_FAILED(sample->SetUnknown(MFSampleExtension_Token, token));
    return sample.CopyTo(result);
}

// The event queue remains alive until the COM object is released. Shutdown wakes blocking readers.
#define MEDIA_EVENTS(queue)                                                                                          \
    STDMETHODIMP GetEvent(DWORD flags, IMFMediaEvent** event) override                                                \
    { return queue->GetEvent(flags, event); }                                                                        \
    STDMETHODIMP BeginGetEvent(IMFAsyncCallback* callback, IUnknown* state) override                                  \
    { return queue->BeginGetEvent(callback, state); }                                                                \
    STDMETHODIMP EndGetEvent(IMFAsyncResult* result, IMFMediaEvent** event) override                                  \
    { return queue->EndGetEvent(result, event); }                                                                    \
    STDMETHODIMP QueueEvent(MediaEventType type, REFGUID extended, HRESULT status, const PROPVARIANT* data) override  \
    { return queue->QueueEventParamVar(type, extended, status, data); }

class CameraStream final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
    ChainInterfaces<IMFMediaStream2, IMFMediaStream, IMFMediaEventGenerator>, FtmBase>
{
public:
    HRESULT RuntimeClassInitialize()
    {
        std::array<ComPtr<IMFMediaType>, std::size(videoFormats)> types;
        std::array<IMFMediaType*, std::size(videoFormats)> list{};
        for (size_t i = 0; i < types.size(); ++i)
        {
            RETURN_IF_FAILED(MFCreateMediaType(&types[i]));
            RETURN_IF_FAILED(DescribeVideo(types[i].Get(), videoFormats[i]));
            list[i] = types[i].Get();
        }
        RETURN_IF_FAILED(MFCreateStreamDescriptor(streamId, static_cast<DWORD>(list.size()), list.data(), &descriptor_));
        RETURN_IF_FAILED(DescribeStream(descriptor_.Get()));
        ComPtr<IMFMediaTypeHandler> handler;
        RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
        RETURN_IF_FAILED(handler->SetCurrentMediaType(list[0]));
        // Sleep() and sleep_until() round up to Windows' 15.6 ms tick, which caps 30 fps at 21 and 60 fps at 32.
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!timer_) return HRESULT_FROM_WIN32(GetLastError());
        return MFCreateEventQueue(&events_);
    }

    MEDIA_EVENTS(events_)

    STDMETHODIMP GetMediaSource(IMFMediaSource** source) override
    {
        if (!source) return E_POINTER;
        *source = nullptr;
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return source_.CopyTo(source);
    }

    STDMETHODIMP GetStreamDescriptor(IMFStreamDescriptor** descriptor) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return descriptor_.CopyTo(descriptor);
    }

    STDMETHODIMP RequestSample(IUnknown* token) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (state_ != MF_STREAM_STATE_RUNNING) return MF_E_INVALIDREQUEST;

        WaitUntil(nextFrame_);
        // Keep frames on a fixed schedule so per-frame work doesn't add up; restart it after a stall.
        const auto interval = std::chrono::nanoseconds(1'000'000'000 / format_.framesPerSecond);
        nextFrame_ += interval;
        if (nextFrame_ < Clock::now()) nextFrame_ = Clock::now() + interval;
        ComPtr<IMFSample> sample;
        RETURN_IF_FAILED(MakeSample(format_, markerX_, phoneFrames_, token, &sample));
        markerX_ = (markerX_ + format_.width / 80) % (format_.width - format_.width / 13);
        return events_->QueueEventParamUnk(MEMediaSample, GUID_NULL, S_OK, sample.Get());
    }

    STDMETHODIMP SetStreamState(MF_STREAM_STATE state) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (state_ == MF_STREAM_STATE_STOPPED && state == MF_STREAM_STATE_PAUSED)
            return MF_E_INVALID_STATE_TRANSITION;
        state_ = state;
        return S_OK;
    }

    STDMETHODIMP GetStreamState(MF_STREAM_STATE* state) override
    {
        if (!state) return E_POINTER;
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        *state = state_;
        return S_OK;
    }

    void AttachSource(IMFMediaSource* source)
    {
        source_ = source;
    }

    HRESULT Start(const PROPVARIANT& time)
    {
        std::scoped_lock lock(mutex_);
        RETURN_IF_FAILED(ReadCurrentFormat());
        state_ = MF_STREAM_STATE_RUNNING;
        nextFrame_ = Clock::now();
        return events_->QueueEventParamVar(MEStreamStarted, GUID_NULL, S_OK, &time);
    }

    HRESULT Stop()
    {
        std::scoped_lock lock(mutex_);
        state_ = MF_STREAM_STATE_STOPPED;
        phoneFrames_.Close();
        return events_->QueueEventParamVar(MEStreamStopped, GUID_NULL, S_OK, nullptr);
    }

    void Shutdown()
    {
        std::scoped_lock lock(mutex_);
        closed_ = true;
        phoneFrames_.Close();
        events_->Shutdown();
        source_.Reset();
    }

    ~CameraStream()
    {
        if (timer_) CloseHandle(timer_);
    }

private:
    void WaitUntil(Clock::time_point when)
    {
        const auto remaining = when - Clock::now();
        if (remaining <= Clock::duration::zero()) return;
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::duration_cast<std::chrono::duration<LONGLONG, std::ratio<1, 10'000'000>>>(remaining).count();
        if (due.QuadPart < 0 && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer_, INFINITE);
    }

    // The camera service or app picks one of the offered formats before starting the stream.
    HRESULT ReadCurrentFormat()
    {
        ComPtr<IMFMediaTypeHandler> handler;
        RETURN_IF_FAILED(descriptor_->GetMediaTypeHandler(&handler));
        ComPtr<IMFMediaType> type;
        RETURN_IF_FAILED(handler->GetCurrentMediaType(&type));
        UINT32 width = 0, height = 0, numerator = 0, denominator = 0;
        RETURN_IF_FAILED(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &width, &height));
        RETURN_IF_FAILED(MFGetAttributeRatio(type.Get(), MF_MT_FRAME_RATE, &numerator, &denominator));
        for (const VideoFormat& format : videoFormats)
        {
            if (format.width == width && format.height == height && denominator &&
                format.framesPerSecond == numerator / denominator)
            {
                format_ = format;
                markerX_ = 0;
                return S_OK;
            }
        }
        return MF_E_INVALIDMEDIATYPE;
    }

    std::mutex mutex_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFStreamDescriptor> descriptor_;
    ComPtr<IMFMediaSource> source_;
    MF_STREAM_STATE state_ = MF_STREAM_STATE_STOPPED;
    bool closed_ = false;
    VideoFormat format_ = videoFormats[0];
    DWORD markerX_ = 0;
    Clock::time_point nextFrame_{};
    HANDLE timer_ = nullptr;
    PhoneFrames phoneFrames_;
};

class CameraSource final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
    ChainInterfaces<IMFMediaSourceEx, IMFMediaSource, IMFMediaEventGenerator>,
    IMFSampleAllocatorControl, FtmBase>
{
public:
    HRESULT RuntimeClassInitialize(IMFAttributes* activationAttributes)
    {
        RETURN_IF_FAILED(MFCreateAttributes(&sourceAttributes_, 4));
        RETURN_IF_FAILED(activationAttributes->CopyAllItems(sourceAttributes_.Get()));
        RETURN_IF_FAILED(sourceAttributes_->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, cameraName));
        RETURN_IF_FAILED(MFCreateAttributes(&streamAttributes_, 4));
        RETURN_IF_FAILED(DescribeStream(streamAttributes_.Get()));
        RETURN_IF_FAILED(MFCreateEventQueue(&events_));
        RETURN_IF_FAILED(MakeAndInitialize<CameraStream>(&stream_));
        ComPtr<IMFStreamDescriptor> descriptor;
        RETURN_IF_FAILED(stream_->GetStreamDescriptor(&descriptor));
        IMFStreamDescriptor* descriptors[] = {descriptor.Get()};
        RETURN_IF_FAILED(MFCreatePresentationDescriptor(ARRAYSIZE(descriptors), descriptors, &presentation_));
        RETURN_IF_FAILED(presentation_->SelectStream(0));
        stream_->AttachSource(this);
        return S_OK;
    }

    MEDIA_EVENTS(events_)

    STDMETHODIMP GetCharacteristics(DWORD* characteristics) override
    {
        if (!characteristics) return E_POINTER;
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        *characteristics = MFMEDIASOURCE_IS_LIVE;
        return S_OK;
    }

    STDMETHODIMP CreatePresentationDescriptor(IMFPresentationDescriptor** descriptor) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return presentation_->Clone(descriptor);
    }

    STDMETHODIMP Start(IMFPresentationDescriptor* presentation, const GUID* timeFormat,
        const PROPVARIANT* position) override
    {
        if (!presentation || !position) return E_POINTER;
        if (timeFormat && *timeFormat != GUID_NULL) return MF_E_UNSUPPORTED_TIME_FORMAT;
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;

        BOOL selected = FALSE;
        ComPtr<IMFStreamDescriptor> descriptor;
        RETURN_IF_FAILED(presentation->GetStreamDescriptorByIndex(0, &selected, &descriptor));
        DWORD id = 0;
        RETURN_IF_FAILED(descriptor->GetStreamIdentifier(&id));
        if (!selected || id != streamId) return MF_E_INVALIDREQUEST;

        PROPVARIANT time{};
        time.vt = VT_I8;
        time.hVal.QuadPart = MFGetSystemTime();
        const auto event = streamAnnounced_ ? MEUpdatedStream : MENewStream;
        RETURN_IF_FAILED(events_->QueueEventParamUnk(event, GUID_NULL, S_OK,
            static_cast<IMFMediaStream2*>(stream_.Get())));
        streamAnnounced_ = true;
        RETURN_IF_FAILED(stream_->Start(time));
        return events_->QueueEventParamVar(MESourceStarted, GUID_NULL, S_OK, &time);
    }

    STDMETHODIMP Stop() override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        RETURN_IF_FAILED(stream_->Stop());
        return events_->QueueEventParamVar(MESourceStopped, GUID_NULL, S_OK, nullptr);
    }

    STDMETHODIMP Pause() override { return MF_E_INVALID_STATE_TRANSITION; }

    STDMETHODIMP Shutdown() override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return S_OK;
        closed_ = true;
        events_->Shutdown();
        stream_->Shutdown();
        stream_.Reset();
        return S_OK;
    }

    STDMETHODIMP GetSourceAttributes(IMFAttributes** attributes) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        return sourceAttributes_.CopyTo(attributes);
    }

    STDMETHODIMP GetStreamAttributes(DWORD id, IMFAttributes** attributes) override
    {
        std::scoped_lock lock(mutex_);
        if (closed_) return MF_E_SHUTDOWN;
        if (id != streamId) return MF_E_INVALIDSTREAMNUMBER;
        return streamAttributes_.CopyTo(attributes);
    }

    STDMETHODIMP SetD3DManager(IUnknown*) override { return S_OK; }

    STDMETHODIMP SetDefaultAllocator(DWORD id, IUnknown*) override
    {
        return id == streamId ? S_OK : MF_E_INVALIDSTREAMNUMBER;
    }

    STDMETHODIMP GetAllocatorUsage(DWORD outputId, DWORD* inputId, MFSampleAllocatorUsage* usage) override
    {
        if (!inputId || !usage) return E_POINTER;
        if (outputId != streamId) return MF_E_INVALIDSTREAMNUMBER;
        *inputId = streamId;
        *usage = MFSampleAllocatorUsage_UsesCustomAllocator;
        return S_OK;
    }

private:
    std::mutex mutex_;
    ComPtr<IMFMediaEventQueue> events_;
    ComPtr<IMFPresentationDescriptor> presentation_;
    ComPtr<IMFAttributes> sourceAttributes_;
    ComPtr<IMFAttributes> streamAttributes_;
    ComPtr<CameraStream> stream_;
    bool closed_ = false;
    bool streamAnnounced_ = false;
};

#undef MEDIA_EVENTS

#undef MEDIA_EVENTS
}

HRESULT CreateCameraSource(IMFAttributes* activationAttributes, IMFMediaSource** source)
{
    ComPtr<CameraSource> created;
    RETURN_IF_FAILED(MakeAndInitialize<CameraSource>(&created, activationAttributes));
    return created.CopyTo(source);
}
}
