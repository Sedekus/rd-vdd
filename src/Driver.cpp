/*++

Copyright (c) Microsoft Corporation

--*/
#include "Driver.h"
#include <d3dkmthk.h>
#include <cmath>
#include <cstdio>
using namespace RDVDD;
using namespace std;
using namespace Microsoft::IndirectDisp;
using namespace Microsoft::WRL;

// Descriptor callbacks lack an adapter handle. Admit one device per host process.
static std::atomic<WDFDEVICE> owner{};
struct Slot {
    GUID guid{};
    IDDCX_MONITOR monitor{};
    VIRTUAL_DISPLAY_ADD_PARAMS params{};
    VIRTUAL_DISPLAY_ADD_OUT target{};
    ULONGLONG deadline{}; // Zero for permanent monitors.
    std::array<BYTE,256> edid{};
    DWORD bytes{};
    ModeList list{};
};
static Slot slots[limit];
static std::mutex descriptions;
static std::atomic<bool> modernModes;
static std::atomic<bool> advertiseHdr{true};
IDDCX_BITS_PER_COMPONENT SDRBITS = IDDCX_BITS_PER_COMPONENT_8;
IDDCX_BITS_PER_COMPONENT HDRBITS = IDDCX_BITS_PER_COMPONENT_10;
static inline void FillSignalInfo(DISPLAYCONFIG_VIDEO_SIGNAL_INFO& Mode, DWORD Width, DWORD Height, DWORD VSync, bool bMonitorMode)
{
    Mode.totalSize.cx = Mode.activeSize.cx = Width;
    Mode.totalSize.cy = Mode.activeSize.cy = Height;

    Mode.AdditionalSignalInfo.vSyncFreqDivider = bMonitorMode ? 0 : 1;
    Mode.AdditionalSignalInfo.videoStandard = 255;

    DWORD Denominator = 1000;

    if (modernModes) {
        if (VSync < 1000) {
            VSync *= 1000;
        }
    } else {
        if (VSync % 1000 > 500) {
            VSync = (VSync / 1000) + 1;
        } else {
            VSync /= 1000;
        }
        Denominator = 1;
    }

    Mode.vSyncFreq.Numerator = VSync;
    Mode.vSyncFreq.Denominator = Denominator;
    Mode.hSyncFreq.Numerator = VSync * Height;
    Mode.hSyncFreq.Denominator = Denominator;

    Mode.scanLineOrdering = DISPLAYCONFIG_SCANLINE_ORDERING_PROGRESSIVE;

    Mode.pixelRate = ((UINT64) VSync) * ((UINT64) Width) * ((UINT64) Height) / Denominator;
}

static IDDCX_MONITOR_MODE CreateIddCxMonitorMode(DWORD Width, DWORD Height, DWORD VSync, IDDCX_MONITOR_MODE_ORIGIN Origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER)
{
    IDDCX_MONITOR_MODE Mode = {};

    Mode.Size = sizeof(Mode);
    Mode.Origin = Origin;
    FillSignalInfo(Mode.MonitorVideoSignalInfo, Width, Height, VSync, true);

    return Mode;
}

static IDDCX_MONITOR_MODE2 CreateIddCxMonitorMode2(DWORD Width, DWORD Height, DWORD VSync, IDDCX_MONITOR_MODE_ORIGIN Origin = IDDCX_MONITOR_MODE_ORIGIN_DRIVER)
{
    IDDCX_MONITOR_MODE2 Mode = {};

    Mode.Size = sizeof(Mode);
    Mode.Origin = Origin;
    Mode.BitsPerComponent.Rgb = advertiseHdr ? SDRBITS | HDRBITS : SDRBITS;
    FillSignalInfo(Mode.MonitorVideoSignalInfo, Width, Height, VSync, true);

    return Mode;
}

static IDDCX_TARGET_MODE CreateIddCxTargetMode(DWORD Width, DWORD Height, DWORD VSync)
{
    IDDCX_TARGET_MODE Mode = {};

    Mode.Size = sizeof(Mode);
    FillSignalInfo(Mode.TargetVideoSignalInfo.targetVideoSignalInfo, Width, Height, VSync, false);

    return Mode;
}

static IDDCX_TARGET_MODE2 CreateIddCxTargetMode2(DWORD Width, DWORD Height, DWORD VSync)
{
    IDDCX_TARGET_MODE2 Mode = {};

    Mode.Size = sizeof(Mode);
    Mode.BitsPerComponent.Rgb = advertiseHdr ? SDRBITS | HDRBITS : SDRBITS;
    FillSignalInfo(Mode.TargetVideoSignalInfo.targetVideoSignalInfo, Width, Height, VSync, false);

    return Mode;
}

extern "C" DRIVER_INITIALIZE DriverEntry;

EVT_WDF_DRIVER_DEVICE_ADD ReachVddDeviceAdd;
EVT_WDF_DEVICE_D0_ENTRY ReachVddDeviceD0Entry;

EVT_IDD_CX_ADAPTER_INIT_FINISHED ReachVddAdapterInitFinished;
EVT_IDD_CX_ADAPTER_COMMIT_MODES ReachVddAdapterCommitModes;

EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION ReachVddParseMonitorDescription;
EVT_IDD_CX_MONITOR_GET_DEFAULT_DESCRIPTION_MODES ReachVddMonitorGetDefaultModes;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES ReachVddMonitorQueryModes;

EVT_IDD_CX_MONITOR_ASSIGN_SWAPCHAIN ReachVddMonitorAssignSwapChain;
EVT_IDD_CX_MONITOR_UNASSIGN_SWAPCHAIN ReachVddMonitorUnassignSwapChain;

EVT_IDD_CX_ADAPTER_QUERY_TARGET_INFO ReachVddAdapterQueryTargetInfo;
EVT_IDD_CX_MONITOR_SET_DEFAULT_HDR_METADATA ReachVddMonitorSetDefaultHdrMetadata;
EVT_IDD_CX_PARSE_MONITOR_DESCRIPTION2 ReachVddParseMonitorDescription2;
EVT_IDD_CX_MONITOR_QUERY_TARGET_MODES2 ReachVddMonitorQueryModes2;
EVT_IDD_CX_ADAPTER_COMMIT_MODES2 ReachVddAdapterCommitModes2;

EVT_IDD_CX_MONITOR_SET_GAMMA_RAMP ReachVddMonitorSetGammaRamp;

struct IndirectDeviceContextWrapper
{
    IndirectDeviceContext* pContext;

    void Cleanup()
    {
        delete pContext;
        pContext = nullptr;
    }
};

struct IndirectMonitorContextWrapper
{
    IndirectMonitorContext* pContext;

    void Cleanup()
    {
        delete pContext;
        pContext = nullptr;
    }
};

WDF_DECLARE_CONTEXT_TYPE(AdapterState);
WDF_DECLARE_CONTEXT_TYPE(IndirectDeviceContextWrapper);
WDF_DECLARE_CONTEXT_TYPE(IndirectMonitorContextWrapper);

static bool authorized(WDFREQUEST request) {
    // IndirectKmd opens the device from kernel mode and has no token to check. Requestor mode is set by the I/O manager.
    if (WdfRequestGetRequestorMode(request) == KernelMode) return true;
    bool ok = false;
    auto status = WdfRequestImpersonate(request, SecurityIdentification,
        [](WDFREQUEST, PVOID context) {
            HANDLE token;
            if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) return;
            BYTE sid[SECURITY_MAX_SID_SIZE];
            DWORD bytes = sizeof sid;
            BOOL admin = FALSE;
            if (CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &bytes) &&
                CheckTokenMembership(token, sid, &admin) && admin) {
                *static_cast<bool*>(context) = true;
            } else {
                alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE];
                if (GetTokenInformation(token, TokenUser, user, sizeof user, &bytes))
                    *static_cast<bool*>(context) =
                        IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(user)->User.Sid, WinLocalSystemSid);
            }
            CloseHandle(token);
        }, &ok);
    return NT_SUCCESS(status) && ok;
}

static void OnOpen(WDFDEVICE, WDFREQUEST request, WDFFILEOBJECT) {
    WdfRequestComplete(request, authorized(request) ? STATUS_SUCCESS : STATUS_ACCESS_DENIED);
}

static IndirectDeviceContext* context(WDFDEVICE device) {
    return WdfObjectGet_IndirectDeviceContextWrapper(device)->pContext;
}

static void Watchdog(WDFTIMER timer) {
    auto dev = context(reinterpret_cast<WDFDEVICE>(WdfTimerGetParentObject(timer)));
    std::lock_guard guard(dev->control);
    if (dev->powered) dev->Expire(GetTickCount64());
}

static NTSTATUS PowerDown(WDFDEVICE device, WDF_POWER_DEVICE_STATE next) {
    auto dev = context(device);
    {
        std::lock_guard guard(dev->control);
        dev->powered = false;
        if (next == WdfPowerDeviceD3Final) dev->Disconnect();
    }
    WdfTimerStop(dev->timer, TRUE);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
extern "C" NTSTATUS DriverEntry(
    PDRIVER_OBJECT  pDriverObject,
    PUNICODE_STRING pRegistryPath
)
{
    WDF_DRIVER_CONFIG Config;
    WDF_OBJECT_ATTRIBUTES Attributes;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attributes);

    WDF_DRIVER_CONFIG_INIT(&Config,
        ReachVddDeviceAdd
    );

    return WdfDriverCreate(pDriverObject, pRegistryPath, &Attributes, &Config, WDF_NO_HANDLE);
}

VOID ReachVddIoDeviceControl(
    _In_ WDFDEVICE Device,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
);

_Use_decl_annotations_
NTSTATUS ReachVddDeviceAdd(WDFDRIVER Driver, PWDFDEVICE_INIT pDeviceInit)
{
    NTSTATUS Status = STATUS_SUCCESS;
    WDF_PNPPOWER_EVENT_CALLBACKS PnpPowerCallbacks;

    UNREFERENCED_PARAMETER(Driver);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&PnpPowerCallbacks);
    PnpPowerCallbacks.EvtDeviceD0Entry = ReachVddDeviceD0Entry;

    PnpPowerCallbacks.EvtDeviceD0Exit = PowerDown;
    WDF_FILEOBJECT_CONFIG file;
    WDF_FILEOBJECT_CONFIG_INIT(&file, OnOpen, nullptr, nullptr);
    WdfDeviceInitSetFileObjectConfig(pDeviceInit, &file, WDF_NO_OBJECT_ATTRIBUTES);
    WdfDeviceInitSetPnpPowerEventCallbacks(pDeviceInit, &PnpPowerCallbacks);

    IDD_CX_CLIENT_CONFIG IddConfig;
    IDD_CX_CLIENT_CONFIG_INIT(&IddConfig);

    IddConfig.EvtIddCxDeviceIoControl = ReachVddIoDeviceControl;

    IddConfig.EvtIddCxAdapterInitFinished = ReachVddAdapterInitFinished;

    IddConfig.EvtIddCxMonitorGetDefaultDescriptionModes = ReachVddMonitorGetDefaultModes;
    IddConfig.EvtIddCxMonitorAssignSwapChain = ReachVddMonitorAssignSwapChain;
    IddConfig.EvtIddCxMonitorUnassignSwapChain = ReachVddMonitorUnassignSwapChain;

    if (IDD_IS_FIELD_AVAILABLE(IDD_CX_CLIENT_CONFIG, EvtIddCxAdapterQueryTargetInfo))
    {
        IddConfig.EvtIddCxAdapterQueryTargetInfo = ReachVddAdapterQueryTargetInfo;
        IddConfig.EvtIddCxMonitorSetDefaultHdrMetaData = ReachVddMonitorSetDefaultHdrMetadata;
        IddConfig.EvtIddCxParseMonitorDescription2 = ReachVddParseMonitorDescription2;
        IddConfig.EvtIddCxMonitorQueryTargetModes2 = ReachVddMonitorQueryModes2;
        IddConfig.EvtIddCxAdapterCommitModes2 = ReachVddAdapterCommitModes2;
        IddConfig.EvtIddCxMonitorSetGammaRamp = ReachVddMonitorSetGammaRamp;
    } else {
        IddConfig.EvtIddCxParseMonitorDescription = ReachVddParseMonitorDescription;
        IddConfig.EvtIddCxMonitorQueryTargetModes = ReachVddMonitorQueryModes;
        IddConfig.EvtIddCxAdapterCommitModes = ReachVddAdapterCommitModes;
    }

    Status = IddCxDeviceInitConfig(pDeviceInit, &IddConfig);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    WDF_OBJECT_ATTRIBUTES Attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attr, IndirectDeviceContextWrapper);
    Attr.EvtDestroyCallback = [](WDFOBJECT Object)
    {
        auto* pContext = WdfObjectGet_IndirectDeviceContextWrapper(Object);
        if (pContext)
        {
            pContext->Cleanup();
        }
    };

    WDFDEVICE Device = nullptr;
    Status = WdfDeviceCreate(&pDeviceInit, &Attr, &Device);
    if (!NT_SUCCESS(Status))
    {
        return Status;
    }

    Status = WdfDeviceCreateDeviceInterface(
        Device,
        &RDVDD_INTERFACE_GUID,
        NULL
    );

    if (!NT_SUCCESS(Status)) {
        return Status;
    }

    Status = IddCxDeviceInitialize(Device);

    if (!NT_SUCCESS(Status)) return Status;
    auto dev = new (std::nothrow) IndirectDeviceContext(Device);
    if (!dev) return STATUS_INSUFFICIENT_RESOURCES;
    WDFDEVICE empty = nullptr;
    if (!owner.compare_exchange_strong(empty, Device)) {
        delete dev;
        return STATUS_DEVICE_BUSY;
    }
    modernModes = IDD_IS_FIELD_AVAILABLE(IDD_CX_CLIENT_CONFIG, EvtIddCxAdapterQueryTargetInfo);
    WdfObjectGet_IndirectDeviceContextWrapper(Device)->pContext = dev;

    WDF_TIMER_CONFIG config;
    WDF_TIMER_CONFIG_INIT(&config, Watchdog);
    config.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&Attr);
    Attr.ParentObject = Device;
    Attr.ExecutionLevel = WdfExecutionLevelPassive;
    return WdfTimerCreate(&config, &Attr, &dev->timer);
}

_Use_decl_annotations_
NTSTATUS ReachVddDeviceD0Entry(WDFDEVICE Device, WDF_POWER_DEVICE_STATE PreviousState)
{
    UNREFERENCED_PARAMETER(PreviousState);

    auto dev = context(Device);
    // WDF serializes power transitions. Init can complete before this call returns.
    auto status = dev->InitAdapter();
    std::lock_guard guard(dev->control);
    if (NT_SUCCESS(status)) {
        dev->powered = true;
        status = dev->Ready(nullptr);
    }
    return status;
}

Direct3DDevice::Direct3DDevice(LUID AdapterLuid) : AdapterLuid(AdapterLuid)
{
}

HRESULT Direct3DDevice::Init()
{
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&DxgiFactory));
    if (FAILED(hr))
    {
        return hr;
    }

    hr = DxgiFactory->EnumAdapterByLuid(AdapterLuid, IID_PPV_ARGS(&Adapter));
    if (FAILED(hr))
    {
        return hr;
    }

    hr = D3D11CreateDevice(Adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &Device, nullptr, &DeviceContext);
    if (FAILED(hr))
    {
        return hr;
    }

    return S_OK;
}

SwapChainProcessor::SwapChainProcessor(IDDCX_SWAPCHAIN hSwapChain, shared_ptr<Direct3DDevice> Device, HANDLE NewFrameEvent)
{
    m_hTerminateEvent.Attach(CreateEvent(nullptr, TRUE, FALSE, nullptr));
    auto worker = new (std::nothrow) Worker{};
    auto duplicate = [](HANDLE source, Microsoft::WRL::Wrappers::Event& event) {
        HANDLE copy = nullptr;
        if (!DuplicateHandle(GetCurrentProcess(), source, GetCurrentProcess(), &copy,
                             0, FALSE, DUPLICATE_SAME_ACCESS)) return false;
        event.Attach(copy);
        return true;
    };
    if (worker && m_hTerminateEvent.Get() && duplicate(NewFrameEvent, worker->frame)
        && duplicate(m_hTerminateEvent.Get(), worker->m_hTerminateEvent)) {
        worker->m_hSwapChain = hSwapChain;
        worker->m_Device = std::move(Device);
        WdfObjectReference(hSwapChain);
        m_hThread.Attach(CreateThread(nullptr, 0, RunThread, worker, 0, nullptr));
        if (m_hThread.Get()) return; // Only the thread owns worker now.
        WdfObjectDereference(hSwapChain);
    }
    delete worker;
    WdfObjectDelete(hSwapChain);
}

SwapChainProcessor::~SwapChainProcessor()
{
    if (m_hTerminateEvent.Get()) SetEvent(m_hTerminateEvent.Get());

    if (m_hThread.Get())
    {
        WaitForSingleObject(m_hThread.Get(), 250);
    }
}

DWORD CALLBACK SwapChainProcessor::RunThread(LPVOID Argument)
{
    std::unique_ptr<Worker> worker(static_cast<Worker*>(Argument));
    worker->Run();
    return 0;
}

void SwapChainProcessor::Worker::Run()
{
    DWORD AvTask = 0;
    HANDLE AvTaskHandle = AvSetMmThreadCharacteristicsW(L"DisplayPostProcessing", &AvTask);

    RunCore();

    WdfObjectDelete((WDFOBJECT)m_hSwapChain);
    WdfObjectDereference(m_hSwapChain);
    m_hSwapChain = nullptr;

    if (AvTaskHandle) AvRevertMmThreadCharacteristics(AvTaskHandle);
}

void SwapChainProcessor::Worker::RunCore()
{
    ComPtr<IDXGIDevice> DxgiDevice;
    HRESULT hr = m_Device->Device.As(&DxgiDevice);
    if (FAILED(hr))
    {
        return;
    }

    IDARG_IN_SWAPCHAINSETDEVICE SetDevice = {};
    SetDevice.pDevice = DxgiDevice.Get();

    hr = IddCxSwapChainSetDevice(m_hSwapChain, &SetDevice);
    if (FAILED(hr))
    {
        return;
    }

    // A continuously ready frame event must not starve cancellation.
    while (WaitForSingleObject(m_hTerminateEvent.Get(), 0) == WAIT_TIMEOUT)
    {
        ComPtr<IDXGIResource> AcquiredBuffer;

        IDXGIResource* pSurface;

        if (IDD_IS_FUNCTION_AVAILABLE(IddCxSwapChainReleaseAndAcquireBuffer2)) {
            IDARG_IN_RELEASEANDACQUIREBUFFER2 BufferInArgs = {};
            BufferInArgs.Size = sizeof(BufferInArgs);
            IDARG_OUT_RELEASEANDACQUIREBUFFER2 Buffer = {};
            hr = IddCxSwapChainReleaseAndAcquireBuffer2(m_hSwapChain, &BufferInArgs, &Buffer);
            pSurface = Buffer.MetaData.pSurface;
        }
        else
        {
            IDARG_OUT_RELEASEANDACQUIREBUFFER Buffer = {};
            hr = IddCxSwapChainReleaseAndAcquireBuffer(m_hSwapChain, &Buffer);
            pSurface = Buffer.MetaData.pSurface;
        }

        if (hr == E_PENDING)
        {
            HANDLE WaitHandles [] =
            {
                frame.Get(),
                m_hTerminateEvent.Get()
            };
            DWORD WaitResult = WaitForMultipleObjects(ARRAYSIZE(WaitHandles), WaitHandles, FALSE, 16);
            if (WaitResult == WAIT_OBJECT_0 || WaitResult == WAIT_TIMEOUT)
            {
                continue;
            }
            else if (WaitResult == WAIT_OBJECT_0 + 1)
            {
                break;
            }
            else
            {
                hr = HRESULT_FROM_WIN32(WaitResult);
                break;
            }
        }
        else if (SUCCEEDED(hr))
        {
            AcquiredBuffer.Attach(pSurface);

            AcquiredBuffer.Reset();

            hr = IddCxSwapChainFinishedProcessingFrame(m_hSwapChain);
            if (FAILED(hr))
            {
                break;
            }

        }
        else
        {
            break;
        }
    }
}

IndirectDeviceContext::IndirectDeviceContext(_In_ WDFDEVICE WdfDevice) :
    m_WdfDevice(WdfDevice)
{
}

IndirectDeviceContext::~IndirectDeviceContext() {
    if (owner.load() == m_WdfDevice) {
        std::lock_guard guard(descriptions);
        for (auto& slot : slots) slot = {};
        owner = nullptr;
    }
}

static Options readOptions() {
    Options opts{};
    HKEY key{};
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, settingsPath, 0, KEY_QUERY_VALUE | KEY_WOW64_64KEY, &key))
        return opts;
    auto number = [&](PCWSTR name) -> DWORD {
        DWORD value{}, size=sizeof value, type{};
        if (RegQueryValueExW(key,name,nullptr,&type,reinterpret_cast<BYTE*>(&value),&size) ||
            type!=REG_DWORD || size!=sizeof value) return MAXDWORD;
        return value;
    };
    advertiseHdr=number(L"Hdr")!=0;
    opts.count=permanentCount(number(L"PermanentCount"));
    opts.seconds=period(number(L"Watchdog"));
    auto stringValue = [&](PCWSTR name, auto& dest) {
        DWORD size=sizeof dest;
        if (RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,dest,&size) ||
            (wcslen(dest)+1)*sizeof(wchar_t)!=size) dest[0]=0;
    };
    wchar_t name[14]{}, modes[4096]{};
    stringValue(L"Name",name);
    if (validName(name))
        for (size_t i=0; name[i]; ++i) opts.name[i]=char(name[i]);
    stringValue(L"Modes",modes);
    opts.extra.parse(modes);
    stringValue(L"Gpu",opts.gpu);
    DWORD size=sizeof opts.edid;
    if (!RegGetValueW(key,nullptr,L"Edid",RRF_RT_REG_BINARY,nullptr,opts.edid,&size) &&
        validEdid(opts.edid,size)) opts.bytes=size;
    RegCloseKey(key);
    return opts;
}

// The indirect adapter can expose the same DXGI description as the physical GPU.
static bool renderDevice(LUID id) {
    D3DKMT_OPENADAPTERFROMLUID open{id};
    if (!NT_SUCCESS(D3DKMTOpenAdapterFromLuid(&open))) return false;
    D3DKMT_ADAPTERTYPE type{};
    D3DKMT_QUERYADAPTERINFO query{open.hAdapter,KMTQAITYPE_ADAPTERTYPE,&type,sizeof type};
    auto status=D3DKMTQueryAdapterInfo(&query);
    D3DKMT_CLOSEADAPTER close{open.hAdapter};
    D3DKMTCloseAdapter(&close);
    return NT_SUCCESS(status) && type.RenderSupported && !type.IndirectDisplayDevice && !type.SoftwareDevice;
}

static LUID findGpu(PCWSTR name) {
    ComPtr<IDXGIFactory1> factory;
    if (*name && SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        for (UINT i=0;; ++i) {
            ComPtr<IDXGIAdapter1> gpu;
            if (FAILED(factory->EnumAdapters1(i,&gpu))) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (SUCCEEDED(gpu->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                !_wcsicmp(name,desc.Description) && renderDevice(desc.AdapterLuid)) return desc.AdapterLuid;
        }
    }
    return {};
}

NTSTATUS IndirectDeviceContext::InitAdapter() {
    if (m_Adapter) return STATUS_SUCCESS;

    advertiseHdr=true;
    options = readOptions();
    IDDCX_ADAPTER_CAPS AdapterCaps = {};
    AdapterCaps.Size = sizeof(AdapterCaps);

    if (IDD_IS_FUNCTION_AVAILABLE(IddCxSwapChainReleaseAndAcquireBuffer2)) {
        AdapterCaps.Flags = IDDCX_ADAPTER_FLAGS_CAN_PROCESS_FP16;
    }

    AdapterCaps.MaxMonitorsSupported = limit; // Preserve saved connector indices.
    AdapterCaps.EndPointDiagnostics.Size = sizeof(AdapterCaps.EndPointDiagnostics);
    AdapterCaps.EndPointDiagnostics.GammaSupport = IDDCX_FEATURE_IMPLEMENTATION_NONE;
    AdapterCaps.EndPointDiagnostics.TransmissionType = IDDCX_TRANSMISSION_TYPE_WIRED_OTHER;

    AdapterCaps.EndPointDiagnostics.pEndPointFriendlyName = L"ReachRD Virtual Display Adapter";
    AdapterCaps.EndPointDiagnostics.pEndPointManufacturerName = L"ReachRD";
    AdapterCaps.EndPointDiagnostics.pEndPointModelName = L"ReachVdd";

    IDDCX_ENDPOINT_VERSION Version = {};
    Version.Size = sizeof(Version);
    Version.MajorVer = 1;
    AdapterCaps.EndPointDiagnostics.pFirmwareVersion = &Version;
    AdapterCaps.EndPointDiagnostics.pHardwareVersion = &Version;

    WDF_OBJECT_ATTRIBUTES Attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attr, AdapterState);

    IDARG_IN_ADAPTER_INIT AdapterInit = {};
    AdapterInit.WdfDevice = m_WdfDevice;
    AdapterInit.pCaps = &AdapterCaps;
    AdapterInit.ObjectAttributes = &Attr;

    IDARG_OUT_ADAPTER_INIT AdapterInitOut;
    NTSTATUS Status = IddCxAdapterInitAsync(&AdapterInit, &AdapterInitOut);

    if (NT_SUCCESS(Status))
    {
        m_Adapter = AdapterInitOut.AdapterObject;
    }
    return Status;
}

void IndirectDeviceContext::SetRenderAdapter(const LUID& AdapterLuid) {
    IDARG_IN_ADAPTERSETRENDERADAPTER inArgs{AdapterLuid};
    IddCxAdapterSetRenderAdapter(m_Adapter, &inArgs);
}

NTSTATUS IndirectDeviceContext::CreateMonitor(UINT index, const VIRTUAL_DISPLAY_ADD_PARAMS& p,
                                              const ModeList& list, VIRTUAL_DISPLAY_ADD_OUT& result) {
    auto& slot = slots[index];
    WDF_OBJECT_ATTRIBUTES Attr;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&Attr, IndirectMonitorContextWrapper);
    Attr.EvtDestroyCallback = [](WDFOBJECT object) {
        WdfObjectGet_IndirectMonitorContextWrapper(object)->Cleanup();
    };
    std::array<BYTE,256> edid{};
    DWORD bytes=128;
    if (options.bytes && p.MonitorGuid==permanentMonitor().MonitorGuid) {
        bytes=options.bytes;
        memcpy(edid.data(),options.edid,bytes);
    } else {
        auto base=monitorEdid(p,options.name[0] ? options.name : "ReachRD");
        memcpy(edid.data(),base.data(),base.size());
    }
    // Arrival can synchronously request modes. Release descriptions before calling IddCx.
    {
        std::lock_guard guard(descriptions);
        for (auto& item : slots)
            if (item.list.count && item.bytes == bytes && item.edid == edid) return STATUS_OBJECT_NAME_COLLISION;
        slot.bytes = bytes;
        slot.edid = edid;
        slot.list = list;
    }
    IDDCX_MONITOR_INFO MonitorInfo = {};
    MonitorInfo.Size = sizeof(MonitorInfo);
    MonitorInfo.MonitorType = DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI;
    MonitorInfo.ConnectorIndex = index;

    MonitorInfo.MonitorDescription.Size = sizeof(MonitorInfo.MonitorDescription);
    MonitorInfo.MonitorDescription.Type = IDDCX_MONITOR_DESCRIPTION_TYPE_EDID;
    MonitorInfo.MonitorDescription.DataSize = bytes;
    MonitorInfo.MonitorDescription.pData = slot.edid.data();
    MonitorInfo.MonitorContainerId = p.MonitorGuid;

    IDARG_IN_MONITORCREATE MonitorCreate = {};
    MonitorCreate.ObjectAttributes = &Attr;
    MonitorCreate.pMonitorInfo = &MonitorInfo;

    IDARG_OUT_MONITORCREATE MonitorCreateOut;
    NTSTATUS Status = IddCxMonitorCreate(m_Adapter, &MonitorCreate, &MonitorCreateOut);

    if (NT_SUCCESS(Status)) {
        auto monitor = MonitorCreateOut.MonitorObject;
        auto ctx = new (std::nothrow) IndirectMonitorContext();
        if (ctx) {
            ctx->list = list;
            WdfObjectGet_IndirectMonitorContextWrapper(monitor)->pContext = ctx;
            IDARG_OUT_MONITORARRIVAL arrival{};
            Status = IddCxMonitorArrival(monitor, &arrival);
            if (NT_SUCCESS(Status)) {
                slot.params = p;
                slot.guid = p.MonitorGuid;
                slot.monitor = monitor;
                result = {arrival.OsAdapterLuid, arrival.OsTargetId};
                return Status;
            }
        } else Status = STATUS_INSUFFICIENT_RESOURCES;
        WdfObjectDelete(monitor);
    }
    std::lock_guard guard(descriptions);
    slot = {};
    return Status;
}

static NTSTATUS removeSlot(Slot& slot) {
    auto ctx = WdfObjectGet_IndirectMonitorContextWrapper(slot.monitor)->pContext;
    {
        std::lock_guard guard(ctx->chainLock);
        ctx->departing = true;
    }
    ctx->UnassignSwapChain();

    // Departure destroys the monitor. Do not access ctx afterwards.
    auto status = IddCxMonitorDeparture(slot.monitor);
    if (!NT_SUCCESS(status)) {
        std::lock_guard guard(ctx->chainLock);
        ctx->departing = false;
    }
    if (NT_SUCCESS(status)) {
        std::lock_guard guard(descriptions);
        slot = {};
    }
    return status;
}

void IndirectDeviceContext::Disconnect() {
    for (auto& slot : slots)
        if (slot.monitor) removeSlot(slot);
}

IndirectMonitorContext::~IndirectMonitorContext() {
    UnassignSwapChain();
}

void IndirectMonitorContext::AssignSwapChain(const IDDCX_MONITOR& MonitorObject, const IDDCX_SWAPCHAIN& SwapChain, const LUID& RenderAdapter, const HANDLE& NewFrameEvent)
{
    std::lock_guard guard(chainLock);
    if (departing) {
        WdfObjectDelete(SwapChain);
        return;
    }
    m_ProcessingThread.reset();

    std::shared_ptr<Direct3DDevice> Device;
    try {
        Device = make_shared<Direct3DDevice>(RenderAdapter);
    } catch (const std::bad_alloc&) {
        WdfObjectDelete(SwapChain);
        return;
    }
    if (FAILED(Device->Init()))
    {
        WdfObjectDelete(SwapChain);
    }
    else
    {
        m_ProcessingThread.reset(new (std::nothrow) SwapChainProcessor(SwapChain, Device, NewFrameEvent));
        if (!m_ProcessingThread) {
            WdfObjectDelete(SwapChain);
            return;
        }

        // Cursor acceleration is optional. Keep the frame processor running on failure.
        if (!cursorEvent.Get()) {
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!event) {
                const DWORD error = GetLastError();
                char message[96];
                sprintf_s(message, "rd_vdd: cursor CreateEventW failed (Win32 %lu)\n", error);
                OutputDebugStringA(message);
                return;
            }
            cursorEvent.Attach(event);
        }
        IDDCX_CURSOR_CAPS cursorInfo = {};
        cursorInfo.Size = sizeof(cursorInfo);
        cursorInfo.ColorXorCursorSupport = IDDCX_XOR_CURSOR_SUPPORT_FULL;
        cursorInfo.AlphaCursorSupport = true;
        cursorInfo.MaxX = cursorMaxPixels;
        cursorInfo.MaxY = cursorMaxPixels;

        IDARG_IN_SETUP_HWCURSOR hwCursor = {};
        hwCursor.CursorInfo = cursorInfo;
        hwCursor.hNewCursorDataAvailable = cursorEvent.Get();

        cursorSetupStatus = IddCxMonitorSetupHardwareCursor(MonitorObject, &hwCursor);
        if (!NT_SUCCESS(cursorSetupStatus)) {
            char message[96];
            sprintf_s(message, "rd_vdd: IddCxMonitorSetupHardwareCursor failed (NTSTATUS 0x%08lX)\n",
                static_cast<ULONG>(cursorSetupStatus));
            OutputDebugStringA(message);
        }
    }
}

void IndirectMonitorContext::UnassignSwapChain() {
    std::lock_guard guard(chainLock);
    m_ProcessingThread.reset();
}

_Use_decl_annotations_
NTSTATUS ReachVddAdapterInitFinished(IDDCX_ADAPTER AdapterObject, const IDARG_IN_ADAPTER_INIT_FINISHED* pInArgs)
{
    auto state = WdfObjectGet_AdapterState(AdapterObject);
    if (!NT_SUCCESS(pInArgs->AdapterInitStatus)) return pInArgs->AdapterInitStatus;
    auto device = owner.load();
    if (!device) return STATUS_DEVICE_NOT_READY;
    auto dev = context(device);
    std::lock_guard guard(dev->control);
    state->finish(pInArgs->AdapterInitStatus);
    return dev->Ready(AdapterObject);
}
_Use_decl_annotations_
NTSTATUS ReachVddAdapterCommitModes(IDDCX_ADAPTER AdapterObject, const IDARG_IN_COMMITMODES* pInArgs)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS ReachVddAdapterCommitModes2(
    IDDCX_ADAPTER AdapterObject,
    const IDARG_IN_COMMITMODES2* pInArgs
)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);

    return STATUS_SUCCESS;
}

static ModeList lookup(const IDDCX_MONITOR_DESCRIPTION& desc) {
    std::lock_guard guard(descriptions);
    for (auto& slot : slots)
        if (slot.list.count && desc.DataSize == slot.bytes && !memcmp(desc.pData, slot.edid.data(), slot.bytes))
            return slot.list;
    return buildModes({}, modernModes);
}

_Use_decl_annotations_
NTSTATUS ReachVddParseMonitorDescription(const IDARG_IN_PARSEMONITORDESCRIPTION* in,
                                              IDARG_OUT_PARSEMONITORDESCRIPTION* out) {
    auto& desc = in->MonitorDescription;
    if (!desc.pData || (desc.DataSize != 128 && desc.DataSize != 256)) return STATUS_INVALID_PARAMETER;
    return lookup(desc).monitorModes(*in, *out, [](VirtualMonitorMode m) {
        return CreateIddCxMonitorMode(m.Width, m.Height, m.VSync,
            IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR);
    });
}

_Use_decl_annotations_
NTSTATUS ReachVddMonitorQueryModes(IDDCX_MONITOR monitor, const IDARG_IN_QUERYTARGETMODES* in,
                                       IDARG_OUT_QUERYTARGETMODES* out) {
    std::lock_guard guard(descriptions);
    const auto& list = WdfObjectGet_IndirectMonitorContextWrapper(monitor)->pContext->list;
    return list.targetModes(*in, *out, [](VirtualMonitorMode m) {
        return CreateIddCxTargetMode(m.Width, m.Height, m.VSync);
    });
}

_Use_decl_annotations_
NTSTATUS ReachVddParseMonitorDescription2(const IDARG_IN_PARSEMONITORDESCRIPTION2* in,
                                              IDARG_OUT_PARSEMONITORDESCRIPTION* out) {
    auto& desc = in->MonitorDescription;
    if (!desc.pData || (desc.DataSize != 128 && desc.DataSize != 256)) return STATUS_INVALID_PARAMETER;
    return lookup(desc).monitorModes(*in, *out, [](VirtualMonitorMode m) {
        return CreateIddCxMonitorMode2(m.Width, m.Height, m.VSync,
            IDDCX_MONITOR_MODE_ORIGIN_MONITORDESCRIPTOR);
    });
}

_Use_decl_annotations_
NTSTATUS ReachVddMonitorQueryModes2(IDDCX_MONITOR monitor, const IDARG_IN_QUERYTARGETMODES2* in,
                                       IDARG_OUT_QUERYTARGETMODES* out) {
    std::lock_guard guard(descriptions);
    const auto& list = WdfObjectGet_IndirectMonitorContextWrapper(monitor)->pContext->list;
    return list.targetModes(*in, *out, [](VirtualMonitorMode m) {
        return CreateIddCxTargetMode2(m.Width, m.Height, m.VSync);
    });
}
_Use_decl_annotations_
NTSTATUS ReachVddMonitorGetDefaultModes(IDDCX_MONITOR MonitorObject, const IDARG_IN_GETDEFAULTDESCRIPTIONMODES* pInArgs, IDARG_OUT_GETDEFAULTDESCRIPTIONMODES* pOutArgs)
{
    UNREFERENCED_PARAMETER(MonitorObject);

    auto list = buildModes({}, modernModes);
    pOutArgs->DefaultMonitorModeBufferOutputCount = list.count;
    pOutArgs->PreferredMonitorModeIdx = 0;
    if (!pInArgs->DefaultMonitorModeBufferInputCount) return STATUS_SUCCESS;
    if (pInArgs->DefaultMonitorModeBufferInputCount < pOutArgs->DefaultMonitorModeBufferOutputCount)
        return STATUS_BUFFER_TOO_SMALL;
    list.copyTo([&](UINT i, VirtualMonitorMode m) {
        pInArgs->pDefaultMonitorModes[i] = CreateIddCxMonitorMode(m.Width, m.Height, m.VSync);
    });
    return STATUS_SUCCESS;
}
_Use_decl_annotations_
NTSTATUS ReachVddMonitorAssignSwapChain(IDDCX_MONITOR MonitorObject, const IDARG_IN_SETSWAPCHAIN* pInArgs)
{
    auto* pMonitorContextWrapper = WdfObjectGet_IndirectMonitorContextWrapper(MonitorObject);
    pMonitorContextWrapper->pContext->AssignSwapChain(MonitorObject, pInArgs->hSwapChain, pInArgs->RenderAdapterLuid, pInArgs->hNextSurfaceAvailable);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS ReachVddMonitorUnassignSwapChain(IDDCX_MONITOR MonitorObject)
{
    auto* pMonitorContextWrapper = WdfObjectGet_IndirectMonitorContextWrapper(MonitorObject);
    pMonitorContextWrapper->pContext->UnassignSwapChain();
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS ReachVddAdapterQueryTargetInfo(
    IDDCX_ADAPTER AdapterObject,
    IDARG_IN_QUERYTARGET_INFO* pInArgs,
    IDARG_OUT_QUERYTARGET_INFO* pOutArgs
)
{
    UNREFERENCED_PARAMETER(AdapterObject);
    UNREFERENCED_PARAMETER(pInArgs);
    pOutArgs->TargetCaps = advertiseHdr ? IDDCX_TARGET_CAPS_HIGH_COLOR_SPACE | IDDCX_TARGET_CAPS_WIDE_COLOR_SPACE
                                       : IDDCX_TARGET_CAPS_NONE;
    pOutArgs->DitheringSupport.Rgb = advertiseHdr ? HDRBITS : IDDCX_BITS_PER_COMPONENT_NONE;

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS ReachVddMonitorSetDefaultHdrMetadata(
    IDDCX_MONITOR MonitorObject,
    const IDARG_IN_MONITOR_SET_DEFAULT_HDR_METADATA* pInArgs
)
{
    UNREFERENCED_PARAMETER(MonitorObject);
    UNREFERENCED_PARAMETER(pInArgs);

    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS ReachVddMonitorSetGammaRamp(
    IDDCX_MONITOR MonitorObject,
    const IDARG_IN_SET_GAMMARAMP* pInArgs
)
{
    UNREFERENCED_PARAMETER(MonitorObject);
    UNREFERENCED_PARAMETER(pInArgs);

    return STATUS_SUCCESS;
}

// Keep inactive assignments across departure and device restart. Serialize via control.
static NTSTATUS reserveConnector(WDFKEY key, const GUID (&active)[limit],
                                 UINT capacity, const GUID& id, UINT& index) {
    DECLARE_CONST_UNICODE_STRING(name, L"MonitorConnectors");
    GUID saved[limit]{};
    ULONG bytes = 0, type = 0;
    auto status = WdfRegistryQueryValue(key, &name, sizeof saved, saved, &bytes, &type);
    if (status == STATUS_OBJECT_NAME_NOT_FOUND) status = STATUS_SUCCESS;
    else if (NT_SUCCESS(status) && (bytes != sizeof saved || type != REG_BINARY))
        status = STATUS_DATA_ERROR;
    if (NT_SUCCESS(status)) {
        index = connector(active, saved, capacity, id);
        if (index == limit) status = STATUS_INVALID_PARAMETER;
        // A temporary display can borrow a disabled permanent connector without claiming it.
        else if (saved[index] != id && !permanentId(saved[index])) {
            for (auto& previous : saved)
                if (previous == id) previous = {};
            saved[index] = id;
            status = WdfRegistryAssignValue(key, &name, REG_BINARY, sizeof saved, saved);
        }
    }
    return status;
}

static Slot* findSlot(const GUID& id) {
    for (auto& slot : slots) if (slot.monitor && slot.guid==id) return &slot;
    return nullptr;
}

void IndirectDeviceContext::Expire(ULONGLONG now) {
    bool pending=false;
    for (auto& slot : slots) {
        if (expired(slot.deadline,now)) removeSlot(slot);
        pending |= slot.deadline!=0;
    }
    if (pending) WdfTimerStart(timer,WDF_REL_TIMEOUT_IN_MS(200));
}

// control serializes arrival, mode changes and D0 exit.
NTSTATUS IndirectDeviceContext::Ready(IDDCX_ADAPTER adapter) {
    if (!powered || (adapter && adapter != m_Adapter) ||
        !WdfObjectGet_AdapterState(m_Adapter)->isReady()) return STATUS_SUCCESS;
    if (IDD_IS_FUNCTION_AVAILABLE(IddCxAdapterSetRenderAdapter)) {
        configuredRender=findGpu(options.gpu);
        auto id=chooseRender(configuredRender,clientHint);
        if (memcmp(&render,&id,sizeof id)) {
            SetRenderAdapter(id);
            render=id;
        }
    }
    Expire(GetTickCount64());
    for (UINT i=0; i<options.count; ++i) {
        auto p=permanentMonitor(i);
        if (findSlot(p.MonitorGuid)) continue;
        auto status=Publish(p,false);
        if (!NT_SUCCESS(status)) return status;
    }
    return STATUS_SUCCESS;
}

static NTSTATUS updateModes(Slot& slot, const ModeList& list) {
    auto ctx = WdfObjectGet_IndirectMonitorContextWrapper(slot.monitor)->pContext;
    ModeList old;
    {
        std::lock_guard guard(descriptions);
        old = slot.list;
        ctx->list = slot.list = list;
    }
    NTSTATUS status = STATUS_NOT_SUPPORTED;
    const auto api = updateApi(modernModes, IDD_IS_FUNCTION_AVAILABLE(IddCxMonitorUpdateModes2),
                               IDD_IS_FUNCTION_AVAILABLE(IddCxMonitorUpdateModes));
    if (api == UpdateApi::V2) {
        OutputDebugStringA("rd_vdd: IddCxMonitorUpdateModes2\n");
        IDDCX_TARGET_MODE2 modes[maxModes]{};
        list.copyTo([&](UINT i, auto m) { modes[i] = CreateIddCxTargetMode2(m.Width,m.Height,m.VSync); });
        IDARG_IN_UPDATEMODES2 args{IDDCX_UPDATE_REASON_OTHER, list.count, modes};
        status = IddCxMonitorUpdateModes2(slot.monitor, &args);
    } else if (api == UpdateApi::V1) {
        OutputDebugStringA("rd_vdd: IddCxMonitorUpdateModes\n");
        IDDCX_TARGET_MODE modes[maxModes]{};
        list.copyTo([&](UINT i, auto m) { modes[i] = CreateIddCxTargetMode(m.Width,m.Height,m.VSync); });
        IDARG_IN_UPDATEMODES args{IDDCX_UPDATE_REASON_OTHER, list.count, modes};
        status = IddCxMonitorUpdateModes(slot.monitor, &args);
    }
    if (!NT_SUCCESS(status)) {
        std::lock_guard guard(descriptions);
        ctx->list = slot.list = old;
    }
    return status;
}

NTSTATUS IndirectDeviceContext::Publish(VIRTUAL_DISPLAY_ADD_PARAMS p, bool temporary, bool change, bool refresh) {
    if (!validMode(modeOf(p))) return STATUS_INVALID_PARAMETER;
    WDFKEY key{};
    auto status = WdfDeviceOpenRegistryKey(m_WdfDevice, PLUGPLAY_REGKEY_DEVICE | WDF_REGKEY_DEVICE_SUBKEY,
        KEY_READ | KEY_SET_VALUE, WDF_NO_OBJECT_ATTRIBUTES, &key);
    if (!NT_SUCCESS(status)) return status;
    UINT index = limit;
    GUID ids[limit]{};
    for (UINT i = 0; i < limit; ++i) {
        ids[i]=slots[i].guid;
        if (ids[i]==p.MonitorGuid) index=i;
    }
    if (index == limit) {
        status = reserveConnector(key, ids, limit, p.MonitorGuid, index);
    }
    if (NT_SUCCESS(status)) {
        auto storage = historyName(p.MonitorGuid);
        UNICODE_STRING name{};
        RtlInitUnicodeString(&name, storage.data());
        ModeHistory raw{}, recent{};
        ULONG bytes = 0, type = 0;
        if (NT_SUCCESS(WdfRegistryQueryValue(key, &name, sizeof raw, &raw, &bytes, &type)))
            recent = readHistory(raw, type, bytes, p.MonitorGuid);
        auto requested = (change || temporary) ? modeOf(p) : initialMode(recent);
        auto& slot = slots[index];
        auto deadline=slot.deadline;
        auto& target=slot.target;
        status = addWithHistory(p.MonitorGuid, requested, recent, modernModes,
            [&](const ModeList& list) -> NTSTATUS {
                if (slot.monitor) {
                    if (!refresh) return updateModes(slot, list);
                    auto old = slot.list;
                    auto result = removeSlot(slot);
                    if (!NT_SUCCESS(result)) return result;
                    result = CreateMonitor(index, p, list, target);
                    if (!NT_SUCCESS(result)) CreateMonitor(index, p, old, target);
                    return result;
                }
                return CreateMonitor(index, p, list, target);
            }, [&](ModeHistory& value) {
                if (!NT_SUCCESS(WdfRegistryAssignValue(key, &name, REG_BINARY, sizeof value, &value)))
                    OutputDebugStringA("rd_vdd: mode history write failed\n");
            },options.extra);
        if (temporary && slot.monitor) {
            slot.deadline=deadline ? deadline : GetTickCount64()+options.seconds*1000;
            WdfTimerStart(timer,WDF_REL_TIMEOUT_IN_MS(200));
        }
    }
    WdfRegistryClose(key);
    return status;
}

NTSTATUS IndirectDeviceContext::Handle(ULONG code, void* input, void* output) {
    std::lock_guard guard(control);
    if (!powered || !m_Adapter || !WdfObjectGet_AdapterState(m_Adapter)->isReady())
        return STATUS_DEVICE_NOT_READY;
    auto now=GetTickCount64();
    Expire(now);
    auto answer=[&](Slot* slot) {
        if (!slot) return STATUS_DEVICE_NOT_READY;
        *static_cast<PVIRTUAL_DISPLAY_ADD_OUT>(output)=slot->target;
        return STATUS_SUCCESS;
    };
    switch (code) {
    case IOCTL_GET_PROTOCOL_VERSION:
        static_cast<PVIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT>(output)->Version = VDAProtocolVersion;
        return STATUS_SUCCESS;
    case IOCTL_APPLY_SETTINGS:
        // An open client handle can veto a PnP restart.
        Disconnect();
        for (auto& slot : slots) if (slot.monitor) return STATUS_DEVICE_BUSY;
        advertiseHdr=true;
        options=readOptions();
        return Ready(nullptr);
    case IOCTL_LIST_MONITORS: {
        MONITOR_LIST list{};
        list.render=render;
        for (auto& slot : slots) if (slot.monitor)
            list.items[list.count++]={slot.guid,slot.target,UINT(slot.deadline!=0)};
        *static_cast<MONITOR_LIST*>(output)=list;
        return STATUS_SUCCESS;
    }
    case IOCTL_GET_WATCHDOG: {
        ULONGLONG next=0;
        for (auto& slot : slots)
            if (slot.deadline && (!next || slot.deadline<next)) next=slot.deadline;
        *static_cast<PVIRTUAL_DISPLAY_GET_WATCHDOG_OUT>(output)=
            {options.seconds,next>now ? UINT((next-now+999)/1000) : 0};
        return STATUS_SUCCESS;
    }
    case IOCTL_DRIVER_PING:
        for (auto& slot : slots) if (slot.deadline) slot.deadline=now+options.seconds*1000;
        return STATUS_SUCCESS;
    case IOCTL_ADD_VIRTUAL_DISPLAY: {
        auto p=*static_cast<PVIRTUAL_DISPLAY_ADD_PARAMS>(input);
        UINT count=0;
        for (auto& slot : slots) if (slot.monitor) ++count;
        if (count>=limit) return STATUS_TOO_MANY_NODES;
        if (permanentId(p.MonitorGuid)) return STATUS_INVALID_PARAMETER;
        if (!validAdd(p,findSlot(p.MonitorGuid)!=nullptr,count)) return STATUS_INVALID_PARAMETER;
        auto status=Publish(p,true);
        return NT_SUCCESS(status) ? answer(findSlot(p.MonitorGuid)) : status;
    }
    case IOCTL_REMOVE_VIRTUAL_DISPLAY:
    case IOCTL_PING_BY_ID: {
        auto slot=findSlot(*static_cast<GUID*>(input));
        if (!slot) return STATUS_NOT_FOUND;
        if (!slot->deadline) return STATUS_ACCESS_DENIED;
        if (code==IOCTL_REMOVE_VIRTUAL_DISPLAY) return removeSlot(*slot);
        slot->deadline=now+options.seconds*1000;
        return STATUS_SUCCESS;
    }
    case IOCTL_GET_TARGET:
        return answer(findSlot(permanentMonitor().MonitorGuid));
    case IOCTL_GET_TARGET_BY_ID:
        return answer(findSlot(*static_cast<GUID*>(input)));
    case IOCTL_OFFER_MODE:
    case IOCTL_REFRESH_DESCRIPTION:
    case IOCTL_OFFER_MODE_BY_ID:
    case IOCTL_REFRESH_DESCRIPTION_BY_ID: {
        // Buffered input can alias output and departure clears the slot.
        auto request=(code==IOCTL_OFFER_MODE || code==IOCTL_REFRESH_DESCRIPTION)
            ? SELECTED_MODE{permanentMonitor().MonitorGuid,*static_cast<MODE_REQUEST*>(input)}
            : *static_cast<SELECTED_MODE*>(input);
        auto slot=findSlot(request.id);
        if (!slot) return STATUS_DEVICE_NOT_READY;
        auto p=slot->params;
        p.Width=request.mode.Width;
        p.Height=request.mode.Height;
        p.RefreshRate=request.mode.RefreshRate;
        auto status=Publish(p,slot->deadline!=0,true,
            code==IOCTL_REFRESH_DESCRIPTION || code==IOCTL_REFRESH_DESCRIPTION_BY_ID);
        return NT_SUCCESS(status) ? answer(slot) : status;
    }
    case IOCTL_SET_RENDER_ADAPTER: {
        if (!IDD_IS_FUNCTION_AVAILABLE(IddCxAdapterSetRenderAdapter)) return STATUS_NOT_SUPPORTED;
        auto hint = static_cast<PVIRTUAL_DISPLAY_SET_RENDER_ADAPTER_PARAMS>(input)->AdapterLuid;
        clientHint = hint;
        auto id = chooseRender(configuredRender, hint);
        if (id.LowPart != render.LowPart || id.HighPart != render.HighPart) {
            SetRenderAdapter(id);
            render = id;
        }
        return STATUS_SUCCESS;
    }
    default:
        return STATUS_INVALID_DEVICE_REQUEST;
    }
}

VOID ReachVddIoDeviceControl(WDFDEVICE device, WDFREQUEST request, size_t out, size_t in, ULONG code) {
    void *input = nullptr, *output = nullptr;
    NTSTATUS status = STATUS_SUCCESS;
    if (!authorized(request)) status = STATUS_ACCESS_DENIED;
    else if (!validSizes(code, in, out)) status = STATUS_INVALID_PARAMETER;
    if (NT_SUCCESS(status) && in) status = WdfRequestRetrieveInputBuffer(request, in, &input, nullptr);
    if (NT_SUCCESS(status) && out) status = WdfRequestRetrieveOutputBuffer(request, out, &output, nullptr);
    if (NT_SUCCESS(status)) status = context(device)->Handle(code, input, output);
    WdfRequestCompleteWithInformation(request, status, NT_SUCCESS(status) ? out : 0);
}
