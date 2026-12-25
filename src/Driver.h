#pragma once

#define NOMINMAX
#define WIN32_NO_STATUS
#include <windows.h>
#undef WIN32_NO_STATUS
#include <bugcodes.h>
#include <wudfwdm.h>
#include <wdf.h>
#include <iddcx.h>

#include <dxgi1_5.h>
#include <d3d11_2.h>
#include <avrt.h>
#include <wrl.h>

#include <memory>

#include "logic.h"
#include <mutex>
#include <atomic>
using RDVDD::ModeList;

namespace Microsoft
{
    namespace WRL
    {
        namespace Wrappers
        {
            typedef HandleT<HandleTraits::HANDLENullTraits> Thread;
        }
    }
}

namespace Microsoft
{
    namespace IndirectDisp
    {
        struct Direct3DDevice
        {
            Direct3DDevice(LUID AdapterLuid);
            HRESULT Init();

            LUID AdapterLuid;
            Microsoft::WRL::ComPtr<IDXGIFactory5> DxgiFactory;
            Microsoft::WRL::ComPtr<IDXGIAdapter1> Adapter;
            Microsoft::WRL::ComPtr<ID3D11Device> Device;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> DeviceContext;
        };

        class SwapChainProcessor
        {
        public:
            SwapChainProcessor(IDDCX_SWAPCHAIN hSwapChain, std::shared_ptr<Direct3DDevice> Device, HANDLE NewFrameEvent);
            ~SwapChainProcessor();

        private:
            static DWORD CALLBACK RunThread(LPVOID Argument);

            struct Worker {
                void Run();
                void RunCore();
                IDDCX_SWAPCHAIN m_hSwapChain;
                std::shared_ptr<Direct3DDevice> m_Device;
                Microsoft::WRL::Wrappers::Event frame, m_hTerminateEvent;
            };
            Microsoft::WRL::Wrappers::Thread m_hThread;
            Microsoft::WRL::Wrappers::Event m_hTerminateEvent;
        };

        class IndirectMonitorContext
        {
        public:
            std::mutex chainLock;
            bool departing = false;
            Microsoft::WRL::Wrappers::Event cursorEvent;
            NTSTATUS cursorSetupStatus = STATUS_UNSUCCESSFUL;
            ModeList list{};

            virtual ~IndirectMonitorContext();

            void AssignSwapChain(const IDDCX_MONITOR& MonitorObject, const IDDCX_SWAPCHAIN& SwapChain, const LUID& RenderAdapter, const HANDLE& NewFrameEvent);
            void UnassignSwapChain();


        private:
            std::unique_ptr<SwapChainProcessor> m_ProcessingThread;
        } ;

        class IndirectDeviceContext
        {
        public:
            IndirectDeviceContext(_In_ WDFDEVICE WdfDevice);
            virtual ~IndirectDeviceContext();

            NTSTATUS InitAdapter();
            std::mutex control;
            bool powered = false;
            RDVDD::Options options{};
            WDFTIMER timer{};
            void Expire(ULONGLONG now);
            LUID render{}, configuredRender{}, clientHint{};
            NTSTATUS Publish(RDVDD::VIRTUAL_DISPLAY_ADD_PARAMS p, bool temporary, bool change = false, bool refresh = false);
            NTSTATUS Ready(IDDCX_ADAPTER adapter);
            NTSTATUS Handle(ULONG code, void* input, void* output);
            void Disconnect();

            void SetRenderAdapter(const LUID& AdapterLuid);

            NTSTATUS CreateMonitor(UINT index, const RDVDD::VIRTUAL_DISPLAY_ADD_PARAMS& p,
                const ModeList& list, RDVDD::VIRTUAL_DISPLAY_ADD_OUT& result);

        protected:
            WDFDEVICE m_WdfDevice;
            IDDCX_ADAPTER m_Adapter{};
        };
    }
}
