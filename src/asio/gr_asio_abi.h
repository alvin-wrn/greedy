#ifndef GR_ASIO_ABI_H
#define GR_ASIO_ABI_H

/* The ASIO driver interface, as hosts call it: the binary layout, written out from the published
   interface (no SDK needed). A driver is an in-process COM object; hosts find it in
   HKLM\SOFTWARE\ASIO\<name> (CLSID, Description) and create it with CoCreateInstance, asking for the
   driver's own CLSID as the interface id.

   On 32-bit Windows the IASIO methods use the thiscall convention (the object in ECX), while the three
   IUnknown methods are stdcall; on 64-bit Windows there is one convention. Callbacks are cdecl. */

#include <windows.h>
#include <objbase.h>
#include <unknwn.h>

#if defined(_WIN64)
#define ASIO_CALL
#else
#define ASIO_CALL __attribute__((thiscall))
#endif

typedef long   ASIOBool;
enum { ASIOFalse = 0, ASIOTrue = 1 };
typedef long   ASIOError;
typedef double ASIOSampleRate;
typedef long   ASIOSampleType;

typedef struct ASIOSamples   { unsigned long hi, lo; } ASIOSamples;
typedef struct ASIOTimeStamp { unsigned long hi, lo; } ASIOTimeStamp;

enum {
    ASE_OK = 0, ASE_SUCCESS = 0x3f4847a0,
    ASE_NotPresent = -1000, ASE_HWMalfunction, ASE_InvalidParameter, ASE_InvalidMode,
    ASE_SPNotAdvancing, ASE_NoClock, ASE_NoMemory
};

enum {                                  /* sample types */
    ASIOSTInt16LSB = 16, ASIOSTInt24LSB = 17, ASIOSTInt32LSB = 18, ASIOSTFloat32LSB = 19, ASIOSTFloat64LSB = 20
};

enum {                                  /* asioMessage selectors */
    kAsioSelectorSupported = 1, kAsioEngineVersion, kAsioResetRequest, kAsioBufferSizeChange, kAsioResyncRequest,
    kAsioLatenciesChanged, kAsioSupportsTimeInfo, kAsioSupportsTimeCode, kAsioMMCCommand, kAsioSupportsInputMonitor,
    kAsioSupportsInputGain, kAsioSupportsInputMeter, kAsioSupportsOutputGain, kAsioSupportsOutputMeter, kAsioOverload
};

typedef struct ASIOClockSource {
    long     index, associatedChannel, associatedGroup;
    ASIOBool isCurrentSource;
    char     name[32];
} ASIOClockSource;

typedef struct ASIOChannelInfo {
    long           channel;
    ASIOBool       isInput, isActive;
    long           channelGroup;
    ASIOSampleType type;
    char           name[32];
} ASIOChannelInfo;

typedef struct ASIOBufferInfo {
    ASIOBool isInput;
    long     channelNum;
    void*    buffers[2];
} ASIOBufferInfo;

enum { kSystemTimeValid = 1, kSamplePositionValid = 2, kSampleRateValid = 4, kSpeedValid = 8 };

typedef struct AsioTimeInfo {
    double         speed;
    ASIOTimeStamp  systemTime;          /* nanoseconds */
    ASIOSamples    samplePosition;
    ASIOSampleRate sampleRate;
    unsigned long  flags;
    char           reserved[12];
} AsioTimeInfo;

typedef struct ASIOTimeCode {
    double        speed;
    ASIOSamples   timeCodeSamples;
    unsigned long flags;
    char          future[64];
} ASIOTimeCode;

typedef struct ASIOTime {
    long         reserved[4];
    AsioTimeInfo timeInfo;
    ASIOTimeCode timeCode;
} ASIOTime;

typedef struct ASIOCallbacks {
    void      (*bufferSwitch)(long index, ASIOBool direct);
    void      (*sampleRateDidChange)(ASIOSampleRate rate);
    long      (*asioMessage)(long selector, long value, void* message, double* opt);
    ASIOTime* (*bufferSwitchTimeInfo)(ASIOTime* params, long index, ASIOBool direct);
} ASIOCallbacks;

typedef struct IASIO IASIO;
typedef struct IASIOVtbl {
    HRESULT   (STDMETHODCALLTYPE* QueryInterface)(IASIO*, REFIID, void**);
    ULONG     (STDMETHODCALLTYPE* AddRef)(IASIO*);
    ULONG     (STDMETHODCALLTYPE* Release)(IASIO*);
    ASIOBool  (ASIO_CALL* init)(IASIO*, void* sys);
    void      (ASIO_CALL* getDriverName)(IASIO*, char* name);         /* up to 32 bytes */
    long      (ASIO_CALL* getDriverVersion)(IASIO*);
    void      (ASIO_CALL* getErrorMessage)(IASIO*, char* text);       /* up to 124 bytes */
    ASIOError (ASIO_CALL* start)(IASIO*);
    ASIOError (ASIO_CALL* stop)(IASIO*);
    ASIOError (ASIO_CALL* getChannels)(IASIO*, long* in, long* out);
    ASIOError (ASIO_CALL* getLatencies)(IASIO*, long* in, long* out);
    ASIOError (ASIO_CALL* getBufferSize)(IASIO*, long* min, long* max, long* pref, long* gran);
    ASIOError (ASIO_CALL* canSampleRate)(IASIO*, ASIOSampleRate rate);
    ASIOError (ASIO_CALL* getSampleRate)(IASIO*, ASIOSampleRate* rate);
    ASIOError (ASIO_CALL* setSampleRate)(IASIO*, ASIOSampleRate rate);
    ASIOError (ASIO_CALL* getClockSources)(IASIO*, ASIOClockSource* clocks, long* count);
    ASIOError (ASIO_CALL* setClockSource)(IASIO*, long ref);
    ASIOError (ASIO_CALL* getSamplePosition)(IASIO*, ASIOSamples* pos, ASIOTimeStamp* stamp);
    ASIOError (ASIO_CALL* getChannelInfo)(IASIO*, ASIOChannelInfo* info);
    ASIOError (ASIO_CALL* createBuffers)(IASIO*, ASIOBufferInfo* infos, long count, long size, ASIOCallbacks* cb);
    ASIOError (ASIO_CALL* disposeBuffers)(IASIO*);
    ASIOError (ASIO_CALL* controlPanel)(IASIO*);
    ASIOError (ASIO_CALL* future)(IASIO*, long selector, void* opt);
    ASIOError (ASIO_CALL* outputReady)(IASIO*);
} IASIOVtbl;
struct IASIO { const IASIOVtbl* lpVtbl; };

#endif
