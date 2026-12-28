#define INITGUID
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RATE_HZ 48000u
#define BUFFER_FRAMES 2880u
#define HUNDRED_NS_PER_SECOND 10000000ll
#define WAIT_MS 2000u
#define ID_CHARS 512

typedef struct Stream {
    IAudioClient *client;
    IAudioCaptureClient *capture;
    IAudioRenderClient *render;
    HANDLE ready;
    int16_t *pending;
    uint32_t pending_from;
    uint32_t pending_to;
    uint32_t buffer_frames;
    bool started;
} Stream;

static bool enter_com(void) {
    return SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED));
}

static void leave_com(bool entered) {
    if (entered) CoUninitialize();
}

static HRESULT open_enumerator(IMMDeviceEnumerator **out) {
    return CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)out);
}

static HRESULT find_device(const char *id, uint64_t id_len, EDataFlow flow, IMMDevice **out) {
    IMMDeviceEnumerator *enumerator = NULL;
    HRESULT result = open_enumerator(&enumerator);
    if (FAILED(result)) return result;
    if (id_len == 0 || (id_len == 7 && memcmp(id, "default", 7) == 0)) {
        result = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, eConsole, out);
    } else {
        WCHAR wide[ID_CHARS];
        int count = id_len < ID_CHARS ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, id, (int)id_len, wide, ID_CHARS - 1) : 0;
        if (count <= 0) {
            result = E_INVALIDARG;
        } else {
            wide[count] = 0;
            result = IMMDeviceEnumerator_GetDevice(enumerator, wide, out);
        }
    }
    IMMDeviceEnumerator_Release(enumerator);
    return result;
}

static void free_stream(Stream *stream) {
    if (stream->client && stream->started) IAudioClient_Stop(stream->client);
    if (stream->capture) IAudioCaptureClient_Release(stream->capture);
    if (stream->render) IAudioRenderClient_Release(stream->render);
    if (stream->client) IAudioClient_Release(stream->client);
    if (stream->ready) CloseHandle(stream->ready);
    free(stream->pending);
    free(stream);
}

static HRESULT start_stream(Stream *stream, IMMDevice *device, bool capture) {
    HRESULT result = IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&stream->client);
    if (FAILED(result)) return result;
    WAVEFORMATEX format = {
        .wFormatTag = WAVE_FORMAT_PCM,
        .nChannels = 1,
        .nSamplesPerSec = RATE_HZ,
        .nAvgBytesPerSec = RATE_HZ * 2,
        .nBlockAlign = 2,
        .wBitsPerSample = 16,
    };
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    REFERENCE_TIME duration = BUFFER_FRAMES * HUNDRED_NS_PER_SECOND / RATE_HZ;
    result = IAudioClient_Initialize(stream->client, AUDCLNT_SHAREMODE_SHARED, flags, duration, 0, &format, NULL);
    if (FAILED(result)) return result;
    stream->ready = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!stream->ready) return E_OUTOFMEMORY;
    result = IAudioClient_SetEventHandle(stream->client, stream->ready);
    if (FAILED(result)) return result;
    result = IAudioClient_GetBufferSize(stream->client, &stream->buffer_frames);
    if (FAILED(result)) return result;
    if (!capture) return IAudioClient_GetService(stream->client, &IID_IAudioRenderClient, (void **)&stream->render);
    stream->pending = calloc(stream->buffer_frames, sizeof(int16_t));
    if (!stream->pending) return E_OUTOFMEMORY;
    result = IAudioClient_GetService(stream->client, &IID_IAudioCaptureClient, (void **)&stream->capture);
    if (FAILED(result)) return result;
    result = IAudioClient_Start(stream->client);
    stream->started = SUCCEEDED(result);
    return result;
}

int32_t hearth_wasapi_open(const uint8_t *id, uint64_t id_len, int32_t capture, uint64_t *out) {
    *out = 0;
    bool entered = enter_com();
    Stream *stream = calloc(1, sizeof(Stream));
    IMMDevice *device = NULL;
    HRESULT result = stream ? find_device((const char *)id, id_len, capture ? eCapture : eRender, &device) : E_OUTOFMEMORY;
    if (SUCCEEDED(result)) result = start_stream(stream, device, capture != 0);
    if (device) IMMDevice_Release(device);
    if (FAILED(result)) {
        if (stream) free_stream(stream);
        leave_com(entered);
        return result;
    }
    *out = (uint64_t)(uintptr_t)stream;
    leave_com(entered);
    return 0;
}

static HRESULT take_packet(Stream *stream) {
    BYTE *data = NULL;
    UINT32 frames = 0;
    DWORD flags = 0;
    HRESULT result = IAudioCaptureClient_GetBuffer(stream->capture, &data, &frames, &flags, NULL, NULL);
    if (result != S_OK) return result;
    uint32_t kept = frames < stream->buffer_frames ? frames : stream->buffer_frames;
    if (flags & AUDCLNT_BUFFERFLAGS_SILENT) {
        memset(stream->pending, 0, kept * sizeof(int16_t));
    } else {
        memcpy(stream->pending, data, kept * sizeof(int16_t));
    }
    stream->pending_from = 0;
    stream->pending_to = kept;
    return IAudioCaptureClient_ReleaseBuffer(stream->capture, frames);
}

int32_t hearth_wasapi_read(uint64_t handle, int16_t *samples, uint64_t frames) {
    Stream *stream = (Stream *)(uintptr_t)handle;
    if (!stream->capture) return E_INVALIDARG;
    uint64_t filled = 0;
    while (filled < frames) {
        uint64_t waiting = stream->pending_to - stream->pending_from;
        if (waiting == 0) {
            HRESULT result = take_packet(stream);
            if (FAILED(result)) return result;
            if (result == AUDCLNT_S_BUFFER_EMPTY && WaitForSingleObject(stream->ready, WAIT_MS) != WAIT_OBJECT_0) {
                return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            }
            continue;
        }
        uint64_t count = waiting < frames - filled ? waiting : frames - filled;
        memcpy(samples + filled, stream->pending + stream->pending_from, count * sizeof(int16_t));
        stream->pending_from += (uint32_t)count;
        filled += count;
    }
    return 0;
}

int32_t hearth_wasapi_write(uint64_t handle, const int16_t *samples, uint64_t frames) {
    Stream *stream = (Stream *)(uintptr_t)handle;
    if (!stream->render) return E_INVALIDARG;
    uint32_t limit = stream->buffer_frames < BUFFER_FRAMES ? stream->buffer_frames : BUFFER_FRAMES;
    uint64_t sent = 0;
    while (sent < frames) {
        UINT32 queued = 0;
        HRESULT result = IAudioClient_GetCurrentPadding(stream->client, &queued);
        if (FAILED(result)) return result;
        uint64_t space = queued < limit ? limit - queued : 0;
        if (space == 0) {
            if (!stream->started) {
                result = IAudioClient_Start(stream->client);
                if (FAILED(result)) return result;
                stream->started = true;
            }
            if (WaitForSingleObject(stream->ready, WAIT_MS) != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
            continue;
        }
        UINT32 count = (UINT32)(space < frames - sent ? space : frames - sent);
        BYTE *data = NULL;
        result = IAudioRenderClient_GetBuffer(stream->render, count, &data);
        if (FAILED(result)) return result;
        memcpy(data, samples + sent, count * sizeof(int16_t));
        result = IAudioRenderClient_ReleaseBuffer(stream->render, count, 0);
        if (FAILED(result)) return result;
        sent += count;
    }
    return 0;
}

void hearth_wasapi_close(uint64_t handle) {
    bool entered = enter_com();
    free_stream((Stream *)(uintptr_t)handle);
    leave_com(entered);
}

static uint64_t append_text(const WCHAR *text, char end, uint8_t *out, uint64_t cap, uint64_t at) {
    int count = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (count <= 0 || at + (uint64_t)count > cap) return 0;
    WideCharToMultiByte(CP_UTF8, 0, text, -1, (char *)out + at, count, NULL, NULL);
    for (uint64_t i = at; i + 1 < at + (uint64_t)count; i++) {
        if (out[i] == '\t' || out[i] == '\n' || out[i] == '\r') out[i] = ' ';
    }
    out[at + (uint64_t)count - 1] = (uint8_t)end;
    return at + (uint64_t)count;
}

static uint64_t append_device(IMMDevice *device, uint8_t *out, uint64_t cap, uint64_t at) {
    LPWSTR id = NULL;
    IPropertyStore *properties = NULL;
    PROPVARIANT name;
    PropVariantInit(&name);
    uint64_t end = 0;
    if (SUCCEEDED(IMMDevice_GetId(device, &id)) && SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &properties))
        && SUCCEEDED(IPropertyStore_GetValue(properties, &PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR) {
        end = append_text(id, '\t', out, cap, at);
        if (end) end = append_text(name.pwszVal, '\n', out, cap, end);
    }
    PropVariantClear(&name);
    if (properties) IPropertyStore_Release(properties);
    CoTaskMemFree(id);
    return end ? end : at;
}

uint64_t hearth_wasapi_devices(int32_t capture, uint8_t *out, uint64_t cap) {
    bool entered = enter_com();
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDeviceCollection *devices = NULL;
    UINT count = 0;
    uint64_t at = 0;
    if (SUCCEEDED(open_enumerator(&enumerator))
        && SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, capture ? eCapture : eRender, DEVICE_STATE_ACTIVE, &devices))
        && SUCCEEDED(IMMDeviceCollection_GetCount(devices, &count))) {
        for (UINT i = 0; i < count; i++) {
            IMMDevice *device = NULL;
            if (FAILED(IMMDeviceCollection_Item(devices, i, &device))) continue;
            at = append_device(device, out, cap, at);
            IMMDevice_Release(device);
        }
    }
    if (devices) IMMDeviceCollection_Release(devices);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
    leave_com(entered);
    return at;
}
