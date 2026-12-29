// A small Direct3D 9, 11 or 12 program like a game: a borderless 320x240 window at 0,0, the top half cleared red
// (204,51,51), the bottom half blue (51,51,204), presented every frame without vsync. Run under Wine with DXVK (D3D9,
// D3D11) or VKD3D-Proton (D3D12), it presents with Vulkan, so vkPost's layer applies its effects to it.
//
//   x86_64-w64-mingw32-gcc -O2 -o dxtest.exe dxtest.c -ld3d9 -ld3d11 -ld3d12 -ldxgi
//   dxtest.exe --api d3d9|d3d11|d3d12 [--frames N] [--faults 1]
//
// --faults 1: another thread makes invalid memory accesses all the time and handles them, as games and their copy
// protection do (Wine makes them Windows exceptions with the signals that vkPost's crash guard uses too); prints "faults
// handled: N" or "faults wrong"
//
// Prints "10 frames drawn" after the tenth frame (the test script takes its screenshot after that) and "frames done"
// at the end; failures are printed with their HRESULT and end the program with exit code 1.
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// defines the interface IDs here (selectany), not every MinGW has the D3D12 ones in libuuid
#include <initguid.h>
#include <d3d9.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDTH  320
#define HEIGHT 240

static const float RED[4]  = {0.8f, 0.2f, 0.2f, 1.0f};
static const float BLUE[4] = {0.2f, 0.2f, 0.8f, 1.0f};

#define CHECK(call)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        HRESULT hr_ = (call);                                                                                          \
        if (FAILED(hr_))                                                                                               \
        {                                                                                                              \
            printf("%s failed: 0x%08lx\n", #call, (unsigned long) hr_);                                                \
            fflush(stdout);                                                                                            \
            exit(1);                                                                                                   \
        }                                                                                                              \
    } while (0)

// --input 1: prints the keys and clicks the program gets
static int printInput;

static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (printInput)
    {
        switch (message)
        {
            case WM_KEYDOWN: printf("input: key %02x down\n", (unsigned) wParam); break;
            case WM_KEYUP: printf("input: key %02x up\n", (unsigned) wParam); break;
            case WM_LBUTTONDOWN: printf("input: click\n"); break;
            case WM_MOUSEWHEEL: printf("input: wheel\n"); break;
            case WM_KILLFOCUS: printf("input: lost the focus\n"); break;
            default: break;
        }
        fflush(stdout);
    }
    if (message == WM_CLOSE)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(window, message, wParam, lParam);
}

static int pumpMessages(void)
{
    MSG message;
    while (PeekMessageA(&message, NULL, 0, 0, PM_REMOVE))
    {
        if (message.message == WM_QUIT)
            return 0;
        DispatchMessageA(&message);
    }
    return 1;
}

static void frameDone(int frame)
{
    if (frame == 9)
    {
        printf("10 frames drawn\n");
        fflush(stdout);
    }
    Sleep(20);
}

static void runD3D9(HWND window, int frames)
{
    IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d)
    {
        printf("Direct3DCreate9 failed\n");
        exit(1);
    }
    D3DPRESENT_PARAMETERS parameters = {0};
    parameters.BackBufferWidth       = WIDTH;
    parameters.BackBufferHeight      = HEIGHT;
    parameters.BackBufferFormat      = D3DFMT_X8R8G8B8;
    parameters.BackBufferCount       = 1;
    parameters.SwapEffect            = D3DSWAPEFFECT_DISCARD;
    parameters.hDeviceWindow         = window;
    parameters.Windowed              = TRUE;
    parameters.PresentationInterval  = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* device         = NULL;
    CHECK(IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device));
    D3DADAPTER_IDENTIFIER9 adapter;
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, D3DADAPTER_DEFAULT, 0, &adapter)))
        printf("adapter: %s\n", adapter.Description);

    const D3DRECT top    = {0, 0, WIDTH, HEIGHT / 2};
    const D3DRECT bottom = {0, HEIGHT / 2, WIDTH, HEIGHT};
    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        CHECK(IDirect3DDevice9_Clear(device, 1, &top, D3DCLEAR_TARGET, D3DCOLOR_XRGB(204, 51, 51), 1.0f, 0));
        CHECK(IDirect3DDevice9_Clear(device, 1, &bottom, D3DCLEAR_TARGET, D3DCOLOR_XRGB(51, 51, 204), 1.0f, 0));
        CHECK(IDirect3DDevice9_Present(device, NULL, NULL, NULL, NULL));
        frameDone(frame);
    }
    IDirect3DDevice9_Release(device);
    IDirect3D9_Release(d3d);
}

static void runD3D11(HWND window, int frames)
{
    DXGI_SWAP_CHAIN_DESC desc               = {0};
    desc.BufferDesc.Width                   = WIDTH;
    desc.BufferDesc.Height                  = HEIGHT;
    desc.BufferDesc.Format                  = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferDesc.RefreshRate.Numerator   = 60;
    desc.BufferDesc.RefreshRate.Denominator = 1;
    desc.SampleDesc.Count                   = 1;
    desc.BufferUsage                        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount                        = 2;
    desc.OutputWindow                       = window;
    desc.Windowed                           = TRUE;
    desc.SwapEffect                         = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const D3D_FEATURE_LEVEL level           = D3D_FEATURE_LEVEL_11_0;
    IDXGISwapChain*         swapchain       = NULL;
    ID3D11Device*           device          = NULL;
    ID3D11DeviceContext*    context         = NULL;
    ID3D11DeviceContext1*   context1        = NULL;
    CHECK(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, &level, 1, D3D11_SDK_VERSION, &desc, &swapchain, &device, NULL, &context));
    CHECK(ID3D11DeviceContext_QueryInterface(context, &IID_ID3D11DeviceContext1, (void**) &context1));

    const D3D11_RECT top    = {0, 0, WIDTH, HEIGHT / 2};
    const D3D11_RECT bottom = {0, HEIGHT / 2, WIDTH, HEIGHT};
    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        // with the flip model, buffer 0 is always the current back buffer
        ID3D11Texture2D*        backBuffer = NULL;
        ID3D11RenderTargetView* view       = NULL;
        CHECK(IDXGISwapChain_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void**) &backBuffer));
        CHECK(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource*) backBuffer, NULL, &view));
        ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, RED, &top, 1);
        ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, BLUE, &bottom, 1);
        ID3D11RenderTargetView_Release(view);
        ID3D11Texture2D_Release(backBuffer);
        CHECK(IDXGISwapChain_Present(swapchain, 0, 0));
        frameDone(frame);
    }
    ID3D11DeviceContext1_Release(context1);
    ID3D11DeviceContext_Release(context);
    IDXGISwapChain_Release(swapchain);
    ID3D11Device_Release(device);
}

static void runD3D12(HWND window, int frames)
{
    ID3D12Device* device = NULL;
    CHECK(D3D12CreateDevice(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void**) &device));

    D3D12_COMMAND_QUEUE_DESC queueDesc = {0};
    queueDesc.Type                     = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ID3D12CommandQueue* queue          = NULL;
    CHECK(ID3D12Device_CreateCommandQueue(device, &queueDesc, &IID_ID3D12CommandQueue, (void**) &queue));

    IDXGIFactory4* factory = NULL;
    CHECK(CreateDXGIFactory2(0, &IID_IDXGIFactory4, (void**) &factory));
    DXGI_SWAP_CHAIN_DESC1 desc = {0};
    desc.Width                 = WIDTH;
    desc.Height                = HEIGHT;
    desc.Format                = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count      = 1;
    desc.BufferUsage           = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount           = 2;
    desc.SwapEffect            = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* swapchain1 = NULL;
    IDXGISwapChain3* swapchain  = NULL;
    CHECK(IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown*) queue, window, &desc, NULL, NULL, &swapchain1));
    CHECK(IDXGISwapChain1_QueryInterface(swapchain1, &IID_IDXGISwapChain3, (void**) &swapchain));

    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {0};
    heapDesc.Type                       = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.NumDescriptors             = 2;
    ID3D12DescriptorHeap* heap          = NULL;
    CHECK(ID3D12Device_CreateDescriptorHeap(device, &heapDesc, &IID_ID3D12DescriptorHeap, (void**) &heap));
    const UINT                  increment = ID3D12Device_GetDescriptorHandleIncrementSize(device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    D3D12_CPU_DESCRIPTOR_HANDLE start;
    // returns a struct: in C (MinGW's headers) the method takes a pointer to the result, like the Windows ABI does
    heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(heap, &start);
    ID3D12Resource* buffers[2] = {NULL, NULL};
    for (UINT i = 0; i < 2; i++)
    {
        CHECK(IDXGISwapChain3_GetBuffer(swapchain, i, &IID_ID3D12Resource, (void**) &buffers[i]));
        D3D12_CPU_DESCRIPTOR_HANDLE handle = {start.ptr + i * increment};
        ID3D12Device_CreateRenderTargetView(device, buffers[i], NULL, handle);
    }

    ID3D12CommandAllocator*    allocator = NULL;
    ID3D12GraphicsCommandList* list      = NULL;
    CHECK(ID3D12Device_CreateCommandAllocator(device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void**) &allocator));
    CHECK(ID3D12Device_CreateCommandList(device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, NULL, &IID_ID3D12GraphicsCommandList, (void**) &list));
    CHECK(ID3D12GraphicsCommandList_Close(list));
    ID3D12Fence* fence = NULL;
    CHECK(ID3D12Device_CreateFence(device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void**) &fence));
    HANDLE event      = CreateEventA(NULL, FALSE, FALSE, NULL);
    UINT64 fenceValue = 0;

    const D3D12_RECT top    = {0, 0, WIDTH, HEIGHT / 2};
    const D3D12_RECT bottom = {0, HEIGHT / 2, WIDTH, HEIGHT};
    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        const UINT index = IDXGISwapChain3_GetCurrentBackBufferIndex(swapchain);
        CHECK(ID3D12CommandAllocator_Reset(allocator));
        CHECK(ID3D12GraphicsCommandList_Reset(list, allocator, NULL));
        D3D12_RESOURCE_BARRIER barrier  = {0};
        barrier.Type                    = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource    = buffers[index];
        barrier.Transition.Subresource  = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore  = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter   = D3D12_RESOURCE_STATE_RENDER_TARGET;
        ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
        D3D12_CPU_DESCRIPTOR_HANDLE handle = {start.ptr + index * increment};
        ID3D12GraphicsCommandList_ClearRenderTargetView(list, handle, RED, 1, &top);
        ID3D12GraphicsCommandList_ClearRenderTargetView(list, handle, BLUE, 1, &bottom);
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter  = D3D12_RESOURCE_STATE_PRESENT;
        ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
        CHECK(ID3D12GraphicsCommandList_Close(list));
        ID3D12CommandList* lists[] = {(ID3D12CommandList*) list};
        ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
        CHECK(IDXGISwapChain3_Present(swapchain, 0, 0));
        // wait for the GPU, so that the allocator can be reset for the next frame
        CHECK(ID3D12CommandQueue_Signal(queue, fence, ++fenceValue));
        if (ID3D12Fence_GetCompletedValue(fence) < fenceValue)
        {
            CHECK(ID3D12Fence_SetEventOnCompletion(fence, fenceValue, event));
            WaitForSingleObject(event, INFINITE);
        }
        frameDone(frame);
    }
    CloseHandle(event);
    ID3D12Fence_Release(fence);
    ID3D12GraphicsCommandList_Release(list);
    ID3D12CommandAllocator_Release(allocator);
    for (UINT i = 0; i < 2; i++)
        ID3D12Resource_Release(buffers[i]);
    ID3D12DescriptorHeap_Release(heap);
    IDXGISwapChain3_Release(swapchain);
    IDXGISwapChain1_Release(swapchain1);
    IDXGIFactory4_Release(factory);
    ID3D12CommandQueue_Release(queue);
    ID3D12Device_Release(device);
}

static volatile LONG faultsStop, faultsHandled, faultsWrong;
static DWORD WINAPI faultThread(void* unused)
{
    (void) unused;
    // a page that isn't there, one that can't be written, and one with a write watch: Wine protects it, notes the write
    // that fails and lets it through
    char* page    = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READONLY);
    char* watched = VirtualAlloc(NULL, 4096, MEM_COMMIT | MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE);
    char  value   = 0;
    while (!faultsStop)
    {
        if (!IsBadReadPtr((void*) 8, 1) || !IsBadWritePtr(page, 1) || IsBadReadPtr(page, 1))
            InterlockedIncrement(&faultsWrong);
        void*     written[1];
        ULONG_PTR count = 1;
        DWORD     size  = 0;
        ResetWriteWatch(watched, 4096);
        *(volatile char*) watched = ++value;
        if (GetWriteWatch(0, watched, 4096, written, &count, &size) != 0 || count != 1 || watched[0] != value)
            InterlockedIncrement(&faultsWrong);
        InterlockedIncrement(&faultsHandled);
    }
    return 0;
}

int main(int argc, char** argv)
{
    const char* api    = "d3d11";
    int         frames = 300;
    int         faults = 0;
    for (int i = 1; i + 1 < argc; i += 2)
    {
        if (!strcmp(argv[i], "--api"))
            api = argv[i + 1];
        else if (!strcmp(argv[i], "--frames"))
            frames = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--faults"))
            faults = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--input"))
            printInput = atoi(argv[i + 1]);
    }

    WNDCLASSA windowClass     = {0};
    windowClass.lpfnWndProc   = windowProc;
    windowClass.hInstance     = GetModuleHandleA(NULL);
    windowClass.lpszClassName = "dxtest";
    RegisterClassA(&windowClass);
    HWND window = CreateWindowA("dxtest", "dxtest", WS_POPUP | WS_VISIBLE, 0, 0, WIDTH, HEIGHT, NULL, NULL, windowClass.hInstance, NULL);
    printf("api: %s\n", api);
    fflush(stdout);
    HANDLE thread = faults ? CreateThread(NULL, 0, faultThread, NULL, 0, NULL) : NULL;

    if (!strcmp(api, "d3d9"))
        runD3D9(window, frames);
    else if (!strcmp(api, "d3d11"))
        runD3D11(window, frames);
    else if (!strcmp(api, "d3d12"))
        runD3D12(window, frames);
    else
    {
        printf("unknown api %s\n", api);
        return 1;
    }
    if (thread)
    {
        faultsStop = 1;
        WaitForSingleObject(thread, 10000);
        if (faultsWrong || !faultsHandled)
            printf("faults wrong: %ld of %ld\n", (long) faultsWrong, (long) faultsHandled);
        else
            printf("faults handled: %ld\n", (long) faultsHandled);
    }
    DestroyWindow(window);
    printf("frames done\n");
    return 0;
}
