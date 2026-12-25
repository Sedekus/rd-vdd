// Shows the virtual monitor and, if a size is given, switches it to that size.
// Usage: vddctl [<width> <height> [Hz or mHz]]. Run it as administrator.
#include "rd_vdd-ioctl.h"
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
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return {};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) !=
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

int main(int argc, char** argv) {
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
    VIRTUAL_DISPLAY_ADD_OUT target{};
    if (!DeviceIoControl(device, IOCTL_GET_TARGET, nullptr, 0, &target, sizeof target, &bytes, nullptr)) {
        printf("The monitor is not ready (error %lu)\n", GetLastError());
        return 1;
    }
    auto name = displayName(target);
    if (name.empty()) {
        puts("The monitor is connected, but Windows does not show it. Press Win+P and choose Extend.");
        return argc > 1;
    }
    printf("%ls, target id %u\n", name.c_str(), target.TargetId);
    if (argc < 3) return 0;

    MODE_REQUEST want{UINT(strtoul(argv[1], nullptr, 10)), UINT(strtoul(argv[2], nullptr, 10)),
                      argc > 3 ? UINT(strtoul(argv[3], nullptr, 10)) : 60};
    DEVMODEW mode{};
    // First without a blink. If Windows does not list the size, reconnect the monitor with a new description.
    for (DWORD command : {IOCTL_OFFER_MODE, IOCTL_REFRESH_DESCRIPTION}) {
        if (!DeviceIoControl(device, command, &want, sizeof want, &target, sizeof target, &bytes, nullptr)) {
            printf("The driver refused the size (error %lu)\n", GetLastError());
            if (command == IOCTL_REFRESH_DESCRIPTION) return 1;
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
