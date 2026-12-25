#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <ntstatus.h>
#include "logic.h"
#include <sddl.h>
#include <objbase.h>
#include <dxgi.h>
#include <setupapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
using namespace RDVDD;

static HANDLE openDriver() {
    auto set = SetupDiGetClassDevsW(&RDVDD_INTERFACE_GUID, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return set;
    HANDLE device = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA item{sizeof item};
    if (SetupDiEnumDeviceInterfaces(set, nullptr, &RDVDD_INTERFACE_GUID, 0, &item)) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &item, nullptr, 0, &size, nullptr);
        std::vector<BYTE> buffer(size);
        auto detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        if (size) detail->cbSize = sizeof *detail;
        if (size && SetupDiGetDeviceInterfaceDetailW(set, &item, detail, size, nullptr, nullptr))
            // The driver has to identify the caller, nothing more.
            device = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    }
    const DWORD error = GetLastError();
    SetupDiDestroyDeviceInfoList(set);
    SetLastError(error);
    return device;
}

// Returns \\.\DISPLAYn, or an empty string while Windows does not show the monitor.
static std::wstring displayName(const VIRTUAL_DISPLAY_ADD_OUT& target) {
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE, &pathCount, &modeCount) != ERROR_SUCCESS) return {};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) !=
        ERROR_SUCCESS) return {};
    for (UINT32 i = 0; i < pathCount; ++i) {
        const auto& to = paths[i].targetInfo;
        if (to.id != target.TargetId || memcmp(&to.adapterId, &target.AdapterLuid, sizeof(LUID))) continue;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof name,
                       paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS) return name.viewGdiDeviceName;
    }
    return {};
}

static bool findMode(const std::wstring& name, const MODE_REQUEST& want, DEVMODEW& mode) {
    const DWORD hz = want.RefreshRate < 1000 ? want.RefreshRate : (want.RefreshRate + 500) / 1000;
    for (int waited = 0; waited < 2000; waited += 100) {
        mode = {};
        mode.dmSize = sizeof mode;
        for (DWORD i = 0; EnumDisplaySettingsW(name.c_str(), i, &mode); ++i)
            if (mode.dmPelsWidth == want.Width && mode.dmPelsHeight == want.Height && mode.dmDisplayFrequency == hz)
                return true;
        Sleep(100);
    }
    return false;
}

static int error(DWORD code=GetLastError()) {
    printf("Error %lu\n",code);
    return 1;
}

static int settings(int argc, wchar_t** argv) {
    const wchar_t* names[]={L"PermanentCount",L"Watchdog",L"Name",L"Modes",L"Gpu",L"Edid",L"Hdr"};
    HKEY key{};
    if (argc==2) {
        auto e=RegOpenKeyExW(HKEY_LOCAL_MACHINE,settingsPath,0,KEY_READ|KEY_WOW64_64KEY,&key);
        if (e && e!=ERROR_FILE_NOT_FOUND) return error(e);
        for (auto name : names) {
            wchar_t data[4096]{};
            DWORD size=sizeof data,type{};
            printf("%ls=",name);
            if (!key || RegGetValueW(key,nullptr,name,RRF_RT_ANY,&type,data,&size)) puts("(default)");
            else if (type==REG_DWORD && size==sizeof(DWORD)) {
                DWORD number;
                memcpy(&number,data,sizeof number);
                printf("%lu\n",number);
            }
            else if (type==REG_SZ) printf("%ls\n",data);
            else {
                for (DWORD i=0; i<size; ++i) printf("%02X",reinterpret_cast<BYTE*>(data)[i]);
                puts("");
            }
        }
        if (key) RegCloseKey(key);
        return 0;
    }
    if (argc!=4) return error(ERROR_INVALID_PARAMETER);
    int n=0;
    while (n<std::size(names) && _wcsicmp(names[n],argv[2])) ++n;
    if (n==std::size(names)) return error(ERROR_INVALID_PARAMETER);
    auto value=argv[3];
    bool reset=!wcscmp(value,L"-");
    DWORD number{},type=REG_SZ,size=DWORD((wcslen(value)+1)*sizeof(wchar_t));
    const BYTE* data=reinterpret_cast<const BYTE*>(value);
    BYTE edid[257]{};
    if (!reset && (n<2 || n==6)) {
        wchar_t* end{};
        number=wcstoul(value,&end,10);
        if (!*value || *end || number>(n==0 ? 10 : n==1 ? 60 : 1) || (n==1 && !number))
            return error(ERROR_INVALID_DATA);
        data=reinterpret_cast<const BYTE*>(&number);
        size=sizeof number;
        type=REG_DWORD;
    } else if (!reset && n==5) {
        FILE* file{};
        if (_wfopen_s(&file,value,L"rb")) return error(ERROR_FILE_NOT_FOUND);
        size=DWORD(fread(edid,1,sizeof edid,file));
        fclose(file);
        if (!validEdid(edid,size)) return error(ERROR_INVALID_DATA);
        type=REG_BINARY;
        data=edid;
    } else if (!reset && ((n==2 && !validName(value)) || (n==4 && wcslen(value)>127) ||
                          (n==3 && wcslen(value)>4095))) return error(ERROR_INVALID_DATA);

    PSECURITY_DESCRIPTOR sd{};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"D:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;LS)",SDDL_REVISION_1,&sd,nullptr)) return error();
    SECURITY_ATTRIBUTES sa{sizeof sa,sd,FALSE};
    auto e=RegCreateKeyExW(HKEY_LOCAL_MACHINE,settingsPath,0,nullptr,0,
        KEY_SET_VALUE|WRITE_DAC|KEY_WOW64_64KEY,&sa,&key,nullptr);
    if (!e) e=RegSetKeySecurity(key,DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,sd);
    LocalFree(sd);
    if (!e) e=reset ? RegDeleteValueW(key,names[n]) : RegSetValueExW(key,names[n],0,type,data,size);
    if (key) RegCloseKey(key);
    return e && !(reset && e==ERROR_FILE_NOT_FOUND) ? error(e) : 0;
}

static int gpus() {
    IDXGIFactory1* factory{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return 1;
    for (UINT i=0;; ++i) {
        IDXGIAdapter1* gpu{};
        if (FAILED(factory->EnumAdapters1(i,&gpu))) break;
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(gpu->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE))
            wprintf(L"%08X:%08X %ls\n",d.AdapterLuid.HighPart,d.AdapterLuid.LowPart,d.Description);
        gpu->Release();
    }
    factory->Release();
    return 0;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout,nullptr,_IONBF,0);
    auto cmd=[&](PCWSTR name) { return argc>1 && !_wcsicmp(argv[1],name); };
    if (cmd(L"get") && argc==2) return settings(argc,argv);
    if (cmd(L"set") && argc==4) return settings(argc,argv);
    if (cmd(L"gpus")) return gpus();
    HANDLE device = openDriver();
    if (device == INVALID_HANDLE_VALUE) {
        printf("Cannot open the driver (error %lu). Is it installed? Are you an administrator?\n", GetLastError());
        return 1;
    }
    DWORD bytes = 0;
    VIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT version{};
    if (!DeviceIoControl(device, IOCTL_GET_PROTOCOL_VERSION, nullptr, 0, &version, sizeof version, &bytes, nullptr) ||
        version.Version.Major != VDAProtocolVersion.Major) {
        printf("Unknown driver version (error %lu)\n", GetLastError());
        return 1;
    }
    if (cmd(L"version")) {
        printf("%u.%u.%u\n",version.Version.Major,version.Version.Minor,version.Version.Incremental);
        return 0;
    }
    if (version.Version.Minor<1) {
        puts("Protocol 2.1 is required. Check the installed version and pending Windows restart.");
        return 1;
    }
    if (cmd(L"apply") && argc==2)
        return DeviceIoControl(device,IOCTL_APPLY_SETTINGS,nullptr,0,nullptr,0,&bytes,nullptr) ? 0 : error();
    if (argc==1 || cmd(L"list")) {
        MONITOR_LIST list{};
        if (!DeviceIoControl(device,IOCTL_LIST_MONITORS,nullptr,0,&list,sizeof list,&bytes,nullptr))
            return error();
        printf("count=%u render=%08X:%08X\n",list.count,list.render.HighPart,list.render.LowPart);
        for (UINT i=0; i<list.count; ++i) {
            auto& m=list.items[i];
            wchar_t guid[40]{};
            StringFromGUID2(m.id,guid,40);
            auto name=displayName(m.target);
            DEVMODEW mode{};
            mode.dmSize=sizeof mode;
            if (!name.empty()) EnumDisplaySettingsW(name.c_str(),ENUM_CURRENT_SETTINGS,&mode);
            printf("%ls %s target=%u %ls %lux%lu\n",guid,m.temporary?"temp":"permanent",
                m.target.TargetId,name.c_str(),mode.dmPelsWidth,mode.dmPelsHeight);
        }
        return 0;
    }
    GUID id=permanentMonitor().MonitorGuid;
    bool selected=cmd(L"remove") || cmd(L"size");
    if (selected && (argc<3 || FAILED(CLSIDFromString(argv[2],&id)))) return error(ERROR_INVALID_PARAMETER);
    if (cmd(L"remove"))
        return DeviceIoControl(device,IOCTL_REMOVE_VIRTUAL_DISPLAY,&id,sizeof id,nullptr,0,&bytes,nullptr) ? 0 : error();
    int first=selected ? 3 : cmd(L"add") ? 2 : 1;
    if (argc<first+2 || argc>first+3) {
        puts("vddctl list | get | set KEY VALUE | apply | gpus | add W H [Hz] | remove GUID | size GUID W H [Hz]");
        return 1;
    }
    MODE_REQUEST want{UINT(_wtoi(argv[first])),UINT(_wtoi(argv[first+1])),
                      argc>first+2 ? UINT(_wtoi(argv[first+2])) : 60};
    VIRTUAL_DISPLAY_ADD_OUT target{};
    if (cmd(L"add")) {
        VIRTUAL_DISPLAY_ADD_PARAMS p{want.Width,want.Height,want.RefreshRate,{},"ReachRD","Temp"};
        if (FAILED(CoCreateGuid(&p.MonitorGuid))) return 1;
        if (!DeviceIoControl(device,IOCTL_ADD_VIRTUAL_DISPLAY,&p,sizeof p,&target,sizeof target,&bytes,nullptr))
            return error();
        wchar_t guid[40]{};
        StringFromGUID2(p.MonitorGuid,guid,40);
        printf("%ls target=%u (Ctrl+C to stop)\n",guid,target.TargetId);
        fflush(stdout);
        for (;;) {
            Sleep(250);
            if (!DeviceIoControl(device,IOCTL_PING_BY_ID,&p.MonitorGuid,sizeof(GUID),nullptr,0,&bytes,nullptr))
                return error();
        }
    }
    SELECTED_MODE request{id,want};
    std::wstring name;
    DEVMODEW mode{};
    // First without a blink. If Windows does not list the size, reconnect the monitor with a new description.
    for (DWORD command : {IOCTL_OFFER_MODE_BY_ID, IOCTL_REFRESH_DESCRIPTION_BY_ID}) {
        if (!DeviceIoControl(device, command, &request, sizeof request, &target, sizeof target, &bytes, nullptr)) {
            printf("The driver refused the size (error %lu)\n", GetLastError());
            if (command == IOCTL_REFRESH_DESCRIPTION_BY_ID) return 1;
            continue;
        }
        for (int i = 0; i < 50 && (name = displayName(target)).empty(); ++i) Sleep(100);
        if (name.empty() || !findMode(name, want, mode)) continue;
        const LONG result = ChangeDisplaySettingsExW(name.c_str(), &mode, nullptr, CDS_UPDATEREGISTRY, nullptr);
        printf(result == DISP_CHANGE_SUCCESSFUL ? "Now %lux%lu, %lu Hz\n" : "Windows refused %lux%lu, %lu Hz\n",
            mode.dmPelsWidth, mode.dmPelsHeight, mode.dmDisplayFrequency);
        return result != DISP_CHANGE_SUCCESSFUL;
    }
    puts("Windows does not offer this size.");
    return 1;
}
