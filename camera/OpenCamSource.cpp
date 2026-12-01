#include "Camera.h"

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
using namespace Microsoft::WRL;
using namespace opencam;
using Clock = std::chrono::steady_clock;
constexpr DWORD streamId = 0;

DWORD Nv12Bytes(DWORD width, DWORD height) { return width * height * 3 / 2; }

bool ReadExactly(HANDLE pipe, void* buffer, DWORD bytes)
{
    auto* cursor = static_cast<BYTE*>(buffer);
    while (bytes > 0)
    {
        DWORD received = 0;
        if (!ReadFile(pipe, cursor, bytes, &received, nullptr) || received == 0) return false;
        cursor += received;
        bytes -= received;
    }
    return true;
}

// Reads the newest phone frame that OpenCam.exe sends through the local pipe.
class PhoneFrames
{
public:
    ~PhoneFrames() { Close(); }

    const BYTE* Read()
    {
        const auto now = Clock::now();
        if (pipe_ == INVALID_HANDLE_VALUE && now >= retry_)
        {
            retry_ = now + std::chrono::seconds(1);
            pipe_ = CreateFileW(pipeName, GENERIC_READ, 0, nullptr, OPEN_EXISTING,
                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        }
        // Drain whatever is queued so the newest frame wins when the phone sends faster than the app reads.
        for (int i = 0; i < 4 && pipe_ != INVALID_HANDLE_VALUE; ++i)
        {
            FrameHeader header{};
            DWORD peeked = 0;
            DWORD pending = 0;
            if (!PeekNamedPipe(pipe_, &header, sizeof header, &peeked, &pending, nullptr))
            {
                Close();
                break;
            }
            if (peeked < sizeof header) break;
            if (header.magic != frameMagic || header.width < 2 || header.height < 2 || header.width > maxWidth ||
                header.height > maxHeight || header.width % 2 || header.height % 2)
            {
                Close();
                break;
            }
            const DWORD bytes = Nv12Bytes(header.width, header.height);
            if (pending < sizeof header + bytes) break;
            if (!ReadExactly(pipe_, &header, sizeof header) || !ReadExactly(pipe_, pixels_.data(), bytes))
            {
                Close();
                break;
            }
            width_ = header.width;
            height_ = header.height;
            lastFrame_ = now;
        }
        return now - lastFrame_ < std::chrono::seconds(1) ? pixels_.data() : nullptr;
    }

    DWORD Width() const { return width_; }
    DWORD Height() const { return height_; }

    void Close()
    {
        if (pipe_ != INVALID_HANDLE_VALUE) CloseHandle(pipe_);
        pipe_ = INVALID_HANDLE_VALUE;
        lastFrame_ = {};
    }

private:
    HANDLE pipe_ = INVALID_HANDLE_VALUE;
    Clock::time_point retry_{};
    Clock::time_point lastFrame_{};
    DWORD width_ = 0;
    DWORD height_ = 0;
    std::vector<BYTE> pixels_ = std::vector<BYTE>(Nv12Bytes(maxWidth, maxHeight));
};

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

void DrawTestFrame(BYTE* pixels, LONG stride, DWORD width, DWORD height, DWORD markerX)
{
    struct Color { BYTE y; BYTE u; BYTE v; };
    constexpr std::array colors{
        Color{180, 128, 128}, Color{162, 44, 142}, Color{131, 156, 44}, Color{112, 72, 58},
        Color{84, 184, 198}, Color{65, 100, 212}, Color{35, 212, 114}, Color{24, 128, 128}
    };
    const DWORD bar = width / static_cast<DWORD>(colors.size());
    const DWORD markerHeight = height * 3 / 20;
    const DWORD markerWidth = width / 13;
    for (DWORD y = 0; y < height; ++y)
    {
        BYTE* row = pixels + stride * static_cast<LONG>(y);
        for (DWORD x = 0; x < width; ++x)
        {
            const bool marker = y >= height - markerHeight && x >= markerX && x < markerX + markerWidth;
            row[x] = marker ? 235 : colors[std::min<DWORD>(x / bar, 7)].y;
        }
    }
    for (DWORD y = 0; y < height / 2; ++y)
    {
        BYTE* row = pixels + stride * static_cast<LONG>(height + y);
        for (DWORD x = 0; x < width; x += 2)
        {
            const bool marker = y >= (height - markerHeight) / 2 && x >= markerX && x < markerX + markerWidth;
            const Color color = marker ? Color{235, 128, 128} : colors[std::min<DWORD>(x / bar, 7)];
            row[x] = color.u;
            row[x + 1] = color.v;
        }
    }
}

// Bilinear scaling of one NV12 plane; channels is 1 for luma and 2 for the interleaved chroma plane.
void ScalePlane(const BYTE* source, DWORD sourceWidth, DWORD sourceHeight, BYTE* target, LONG targetStride,
    DWORD targetWidth, DWORD targetHeight, DWORD channels)
{
    struct Tap { DWORD first; DWORD second; DWORD weight; };
    auto taps = [](DWORD from, DWORD to) {
        std::vector<Tap> result(to);
        for (DWORD i = 0; i < to; ++i)
        {
            const double position = std::max(0.0, (i + 0.5) * from / to - 0.5);
            const DWORD first = std::min(static_cast<DWORD>(position), from - 1);
            result[i] = {first, std::min(first + 1, from - 1), static_cast<DWORD>((position - first) * 256)};
        }
        return result;
    };
    const auto columns = taps(sourceWidth, targetWidth);
    const auto rows = taps(sourceHeight, targetHeight);
    const DWORD sourceStride = sourceWidth * channels;
    for (DWORD y = 0; y < targetHeight; ++y)
    {
        const BYTE* top = source + sourceStride * rows[y].first;
        const BYTE* bottom = source + sourceStride * rows[y].second;
        const DWORD down = rows[y].weight;
        BYTE* out = target + targetStride * static_cast<LONG>(y);
        for (DWORD x = 0; x < targetWidth; ++x)
        {
            const Tap& column = columns[x];
            for (DWORD c = 0; c < channels; ++c)
            {
                const DWORD left = column.first * channels + c;
                const DWORD right = column.second * channels + c;
                const DWORD upper = top[left] * (256 - column.weight) + top[right] * column.weight;
                const DWORD lower = bottom[left] * (256 - column.weight) + bottom[right] * column.weight;
                out[x * channels + c] = static_cast<BYTE>((upper * (256 - down) + lower * down + 32768) >> 16);
            }
        }
    }
}

void CopyPhoneFrame(const BYTE* phone, DWORD phoneWidth, DWORD phoneHeight, BYTE* pixels, LONG stride,
    DWORD width, DWORD height)
{
    if (phoneWidth == width && phoneHeight == height)
    {
        for (DWORD row = 0; row < height * 3 / 2; ++row)
            std::memcpy(pixels + stride * static_cast<LONG>(row), phone + width * row, width);
        return;
    }
    ScalePlane(phone, phoneWidth, phoneHeight, pixels, stride, width, height, 1);
    ScalePlane(phone + phoneWidth * phoneHeight, phoneWidth / 2, phoneHeight / 2,
        pixels + stride * static_cast<LONG>(height), stride, width / 2, height / 2, 2);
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

class CameraActivation final : public RuntimeClass<RuntimeClassFlags<ClassicCom>,
    ChainInterfaces<IMFActivate, IMFAttributes>, FtmBase>
{
public:
    HRESULT RuntimeClassInitialize() { return MFCreateAttributes(&attributes_, 4); }

    STDMETHODIMP ActivateObject(REFIID iid, void** result) override
    {
        std::scoped_lock lock(mutex_);
        if (!source_) RETURN_IF_FAILED(MakeAndInitialize<CameraSource>(&source_, attributes_.Get()));
        return source_->QueryInterface(iid, result);
    }

    STDMETHODIMP ShutdownObject() override
    {
        std::scoped_lock lock(mutex_);
        if (!source_) return S_OK;
        const HRESULT result = source_->Shutdown();
        source_.Reset();
        return result;
    }

    STDMETHODIMP DetachObject() override
    {
        std::scoped_lock lock(mutex_);
        source_.Reset();
        return S_OK;
    }

    // IMFActivate exposes the Media Foundation attribute store to the camera service.
    STDMETHODIMP GetItem(REFGUID k, PROPVARIANT* v) override { return attributes_->GetItem(k, v); }
    STDMETHODIMP GetItemType(REFGUID k, MF_ATTRIBUTE_TYPE* v) override { return attributes_->GetItemType(k, v); }
    STDMETHODIMP CompareItem(REFGUID k, REFPROPVARIANT v, BOOL* r) override { return attributes_->CompareItem(k, v, r); }
    STDMETHODIMP Compare(IMFAttributes* o, MF_ATTRIBUTES_MATCH_TYPE t, BOOL* r) override { return attributes_->Compare(o, t, r); }
    STDMETHODIMP GetUINT32(REFGUID k, UINT32* v) override { return attributes_->GetUINT32(k, v); }
    STDMETHODIMP GetUINT64(REFGUID k, UINT64* v) override { return attributes_->GetUINT64(k, v); }
    STDMETHODIMP GetDouble(REFGUID k, double* v) override { return attributes_->GetDouble(k, v); }
    STDMETHODIMP GetGUID(REFGUID k, GUID* v) override { return attributes_->GetGUID(k, v); }
    STDMETHODIMP GetStringLength(REFGUID k, UINT32* n) override { return attributes_->GetStringLength(k, n); }
    STDMETHODIMP GetString(REFGUID k, LPWSTR v, UINT32 c, UINT32* n) override { return attributes_->GetString(k, v, c, n); }
    STDMETHODIMP GetAllocatedString(REFGUID k, LPWSTR* v, UINT32* n) override { return attributes_->GetAllocatedString(k, v, n); }
    STDMETHODIMP GetBlobSize(REFGUID k, UINT32* n) override { return attributes_->GetBlobSize(k, n); }
    STDMETHODIMP GetBlob(REFGUID k, UINT8* v, UINT32 c, UINT32* n) override { return attributes_->GetBlob(k, v, c, n); }
    STDMETHODIMP GetAllocatedBlob(REFGUID k, UINT8** v, UINT32* n) override { return attributes_->GetAllocatedBlob(k, v, n); }
    STDMETHODIMP GetUnknown(REFGUID k, REFIID iid, LPVOID* v) override { return attributes_->GetUnknown(k, iid, v); }
    STDMETHODIMP SetItem(REFGUID k, REFPROPVARIANT v) override { return attributes_->SetItem(k, v); }
    STDMETHODIMP DeleteItem(REFGUID k) override { return attributes_->DeleteItem(k); }
    STDMETHODIMP DeleteAllItems() override { return attributes_->DeleteAllItems(); }
    STDMETHODIMP SetUINT32(REFGUID k, UINT32 v) override { return attributes_->SetUINT32(k, v); }
    STDMETHODIMP SetUINT64(REFGUID k, UINT64 v) override { return attributes_->SetUINT64(k, v); }
    STDMETHODIMP SetDouble(REFGUID k, double v) override { return attributes_->SetDouble(k, v); }
    STDMETHODIMP SetGUID(REFGUID k, REFGUID v) override { return attributes_->SetGUID(k, v); }
    STDMETHODIMP SetString(REFGUID k, LPCWSTR v) override { return attributes_->SetString(k, v); }
    STDMETHODIMP SetBlob(REFGUID k, const UINT8* v, UINT32 n) override { return attributes_->SetBlob(k, v, n); }
    STDMETHODIMP SetUnknown(REFGUID k, IUnknown* v) override { return attributes_->SetUnknown(k, v); }
    STDMETHODIMP LockStore() override { return attributes_->LockStore(); }
    STDMETHODIMP UnlockStore() override { return attributes_->UnlockStore(); }
    STDMETHODIMP GetCount(UINT32* n) override { return attributes_->GetCount(n); }
    STDMETHODIMP GetItemByIndex(UINT32 i, GUID* k, PROPVARIANT* v) override { return attributes_->GetItemByIndex(i, k, v); }
    STDMETHODIMP CopyAllItems(IMFAttributes* o) override { return attributes_->CopyAllItems(o); }

private:
    std::mutex mutex_;
    ComPtr<IMFAttributes> attributes_;
    ComPtr<CameraSource> source_;
};

class CameraFactory final : public RuntimeClass<RuntimeClassFlags<ClassicCom>, IClassFactory>
{
public:
    STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** result) override
    {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        ComPtr<CameraActivation> activation;
        RETURN_IF_FAILED(MakeAndInitialize<CameraActivation>(&activation));
        return activation->QueryInterface(iid, result);
    }

    STDMETHODIMP LockServer(BOOL) override { return S_OK; }
};
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** result)
{
    if (!result) return E_POINTER;
    *result = nullptr;
    if (clsid != opencam::cameraClsid) return CLASS_E_CLASSNOTAVAILABLE;
    const auto factory = Microsoft::WRL::Make<CameraFactory>();
    return factory ? factory->QueryInterface(iid, result) : E_OUTOFMEMORY;
}

STDAPI DllCanUnloadNow()
{
    return S_FALSE;
}
