// Connects one virtual monitor and keeps it until Enter is pressed or the time is up.
// Usage: vddctl <width> <height> <Hz or mHz> [seconds]. Run it as administrator.
#include "rd_vdd-ioctl.h"
#include <conio.h>
#include <setupapi.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

int main(int argc, char** argv) {
    if (argc < 4) {
        puts("Usage: vddctl <width> <height> <Hz or mHz> [seconds]");
        return 2;
    }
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

    VIRTUAL_DISPLAY_ADD_PARAMS add{};
    add.Width = strtoul(argv[1], nullptr, 10);
    add.Height = strtoul(argv[2], nullptr, 10);
    add.RefreshRate = strtoul(argv[3], nullptr, 10);
    // Keep the GUID constant: Windows then recognises the monitor and restores its place on the desktop.
    add.MonitorGuid = {0x5d2b7c1e, 0x3a94, 0x4f06, {0x8e, 0x21, 0x6b, 0x0d, 0xc7, 0x59, 0x13, 0xa8}};
    strcpy_s(add.DeviceName, "Example");
    strcpy_s(add.SerialNumber, "1");
    VIRTUAL_DISPLAY_ADD_OUT added{};
    if (!DeviceIoControl(device, IOCTL_ADD_VIRTUAL_DISPLAY, &add, sizeof add, &added, sizeof added, &bytes, nullptr)) {
        printf("The driver refused the monitor (error %lu)\n", GetLastError());
        return 1;
    }
    printf("Connected, target id %u. Press Enter to disconnect.\n", added.TargetId);

    const ULONGLONG end = argc > 4 ? GetTickCount64() + 1000ull * strtoul(argv[4], nullptr, 10) : ~0ull;
    int result = 0;
    while (GetTickCount64() < end && !(_kbhit() && _getch() == '\r')) {
        // Without a ping the driver removes every monitor when the watchdog expires (3 s by default).
        if (!DeviceIoControl(device, IOCTL_DRIVER_PING, nullptr, 0, nullptr, 0, &bytes, nullptr)) {
            printf("The driver stopped answering (error %lu)\n", GetLastError());
            result = 1;
            break;
        }
        Sleep(500);
    }
    VIRTUAL_DISPLAY_REMOVE_PARAMS remove{add.MonitorGuid};
    if (!DeviceIoControl(device, IOCTL_REMOVE_VIRTUAL_DISPLAY, &remove, sizeof remove, nullptr, 0, &bytes, nullptr)) {
        printf("The monitor was not removed (error %lu)\n", GetLastError());
        result = 1;
    }
    CloseHandle(device);
    return result;
}
