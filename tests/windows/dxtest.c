// A small Direct3D 9, 11 or 12 (or OpenGL) program like a game: a borderless 320x240 window at 0,0, the top half cleared red
// (204,51,51), the bottom half blue (51,51,204), presented every frame without vsync. Run under Wine with DXVK (D3D9,
// D3D11) or VKD3D-Proton (D3D12), it presents with Vulkan, so vkPost's layer applies its effects to it.
//
//   x86_64-w64-mingw32-gcc -O2 -o dxtest.exe dxtest.c -ld3d9 -ld3d11 -ld3d12 -ldxgi -lopengl32 -lgdi32
//   dxtest.exe --api d3d9|d3d11|d3d12|opengl [--frames N] [--faults 1] [--input 1|2|3] [--depth 1] [--lines 1]
//             [--size WxH|desktop] [--fullscreen 1] (the display mode changes to that size)
//             [--window fixed|resizable] (a window with a title instead; --size is its content's. With D3D9, D3D11 and OpenGL
//             the picture gets another size when the window does, --follow 0: it doesn't)
//             [--samples N] (OpenGL: a multisampled window) [--gamma 1] (OpenGL: a brighter screen) [--resolutions 1] (lists them, and
//             the one that the monitor has)
//             [--exit MILLISECONDS] (another thread ends the program then, while this one draws)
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
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int WIDTH = 320, HEIGHT = 240; // --size 640x480

// --window: the size that the window got meanwhile
static int windowed, follow = 1, newWidth, newHeight;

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

// --lines 1 (Direct3D 9): lines as fine as the program's pixels in the lower half, to see how the picture is scaled
// --input 1: prints the keys and clicks the program gets. 2: it also has the mouse for itself like a first-person game
// (hidden, held in the window, its movements read as raw input), and prints the movements. 3: where the clicks are
static int  printInput;
static HWND gameWindow;

static void takeMouse(HWND window)
{
    const RAWINPUTDEVICE mouse = {0x01, 0x02, 0, window}; // a desktop's mouse
    if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)))
        printf("no raw input: %lu\n", GetLastError());
    RECT  area;
    POINT origin = {0, 0};
    GetClientRect(window, &area);
    ClientToScreen(window, &origin);
    OffsetRect(&area, origin.x, origin.y);
    ShowCursor(FALSE);
    SetCursor(NULL);
    ClipCursor(&area);
}

// --depth 1: draws a scene (3000 vertices) with a depth of 0.25, clears the depth to 1.0 and draws a weapon (6 vertices),
// like many games
static int drawDepth;
static int drawLines;
#define SCENE_VERTICES  3000
#define WEAPON_VERTICES 6

// a vertex shader that draws nothing: behind the camera
static ID3DBlob* compileVertexShader(void)
{
    static const char source[] = "float4 main(uint id : SV_VertexID) : SV_Position { return float4(0, 0, -1, 1); }";
    HMODULE           compiler = LoadLibraryA("d3dcompiler_47.dll");
    pD3DCompile       compile  = compiler ? (pD3DCompile) (void*) GetProcAddress(compiler, "D3DCompile") : NULL;
    ID3DBlob*         code     = NULL;
    if (!compile || FAILED(compile(source, sizeof(source) - 1, NULL, NULL, NULL, "main", "vs_5_0", 0, 0, &code, NULL)))
    {
        printf("can't compile the vertex shader\n");
        exit(1);
    }
    return code;
}

static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (printInput)
    {
        switch (message)
        {
            case WM_KEYDOWN: printf("input: key %02x down\n", (unsigned) wParam); break;
            case WM_KEYUP: printf("input: key %02x up\n", (unsigned) wParam); break;
            case WM_LBUTTONDOWN:
                if (printInput == 3)
                    printf("input: click at %d %d\n", (int) (short) LOWORD(lParam), (int) (short) HIWORD(lParam));
                else
                    printf("input: click\n");
                break;
            case WM_MOUSEWHEEL: printf("input: wheel\n"); break;
            case WM_KILLFOCUS: printf("input: lost the focus\n"); break;
            case WM_INPUT:
            {
                RAWINPUT raw;
                UINT     size = sizeof(raw);
                if (GetRawInputData((HRAWINPUT) lParam, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) != (UINT) -1 && raw.header.dwType == RIM_TYPEMOUSE
                    && (raw.data.mouse.lLastX || raw.data.mouse.lLastY))
                    printf("input: moved %ld %ld\n", raw.data.mouse.lLastX, raw.data.mouse.lLastY);
                break;
            }
            case WM_SETCURSOR:
                if (printInput == 2)
                {
                    SetCursor(NULL);
                    return TRUE;
                }
                break;
            default: break;
        }
        fflush(stdout);
    }
    if (message == WM_CLOSE)
    {
        PostQuitMessage(0);
        return 0;
    }
    if (message == WM_SIZE && windowed && wParam != SIZE_MINIMIZED && LOWORD(lParam) && HIWORD(lParam))
    {
        newWidth  = LOWORD(lParam);
        newHeight = HIWORD(lParam);
        printf("client: %dx%d\n", newWidth, newHeight);
        fflush(stdout);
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

// whether the window has another size than the picture
static int resized(void)
{
    if (!windowed || !follow || !newWidth || (newWidth == WIDTH && newHeight == HEIGHT))
        return 0;
    WIDTH  = newWidth;
    HEIGHT = newHeight;
    printf("picture: %dx%d\n", WIDTH, HEIGHT);
    return 1;
}

static void frameDone(int frame)
{
    if (frame == 9)
    {
        if (printInput == 2)
            takeMouse(gameWindow);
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
    parameters.EnableAutoDepthStencil = drawDepth;
    parameters.AutoDepthStencilFormat = D3DFMT_D24S8;
    IDirect3DDevice9* device         = NULL;
    CHECK(IDirect3D9_CreateDevice(d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &parameters, &device));
    D3DADAPTER_IDENTIFIER9 adapter;
    if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, D3DADAPTER_DEFAULT, 0, &adapter)))
        printf("adapter: %s\n", adapter.Description);

    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        if (resized())
        {
            parameters.BackBufferWidth  = WIDTH;
            parameters.BackBufferHeight = HEIGHT;
            CHECK(IDirect3DDevice9_Reset(device, &parameters));
        }
        const D3DRECT top    = {0, 0, WIDTH, HEIGHT / 2};
        const D3DRECT bottom = {0, HEIGHT / 2, WIDTH, HEIGHT};
        CHECK(IDirect3DDevice9_Clear(device, 1, &top, D3DCLEAR_TARGET, D3DCOLOR_XRGB(204, 51, 51), 1.0f, 0));
        CHECK(IDirect3DDevice9_Clear(device, 1, &bottom, D3DCLEAR_TARGET, D3DCOLOR_XRGB(51, 51, 204), 1.0f, 0));
        if (drawLines)
        {
            // in the lower half: white and black lines of one pixel, and below them single lines of three pixels
            static D3DRECT lines[16384];
            const D3DRECT  half  = {0, HEIGHT / 2, WIDTH, HEIGHT};
            DWORD          count = 0;
            for (int x = 0; x + 1 < WIDTH && count < 16000; x += 2)
                lines[count++] = (D3DRECT) {x, HEIGHT / 2, x + 1, HEIGHT * 3 / 4};
            for (int x = 16; x + 3 < WIDTH && count < 16384; x += 32)
                lines[count++] = (D3DRECT) {x, HEIGHT * 3 / 4, x + 3, HEIGHT};
            CHECK(IDirect3DDevice9_Clear(device, 1, &half, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0));
            CHECK(IDirect3DDevice9_Clear(device, count, lines, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 255, 255), 1.0f, 0));
        }
        if (drawDepth)
        {
            // outside of the window
            static struct
            {
                float x, y, z, rhw;
            } vertices[SCENE_VERTICES];
            for (int i = 0; i < SCENE_VERTICES; i++)
                vertices[i].x = -10.0f - (float) (i % 3), vertices[i].y = -10.0f - (float) (i % 2), vertices[i].rhw = 1.0f;
            CHECK(IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, 0.25f, 0));
            CHECK(IDirect3DDevice9_BeginScene(device));
            CHECK(IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW));
            CHECK(IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, SCENE_VERTICES / 3, vertices, sizeof(vertices[0])));
            CHECK(IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_ZBUFFER, 0, 1.0f, 0));
            CHECK(IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, WEAPON_VERTICES / 3, vertices, sizeof(vertices[0])));
            CHECK(IDirect3DDevice9_EndScene(device));
        }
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

    ID3D11DepthStencilView* depthView    = NULL;
    ID3D11VertexShader*     vertexShader = NULL;
    if (drawDepth)
    {
        D3D11_TEXTURE2D_DESC depthDesc = {0};
        depthDesc.Width                = WIDTH;
        depthDesc.Height               = HEIGHT;
        depthDesc.MipLevels            = 1;
        depthDesc.ArraySize            = 1;
        depthDesc.Format               = DXGI_FORMAT_D24_UNORM_S8_UINT;
        depthDesc.SampleDesc.Count     = 1;
        depthDesc.BindFlags            = D3D11_BIND_DEPTH_STENCIL;
        ID3D11Texture2D* depth         = NULL;
        CHECK(ID3D11Device_CreateTexture2D(device, &depthDesc, NULL, &depth));
        CHECK(ID3D11Device_CreateDepthStencilView(device, (ID3D11Resource*) depth, NULL, &depthView));
        ID3D11Texture2D_Release(depth);
        ID3DBlob* code = compileVertexShader();
        CHECK(ID3D11Device_CreateVertexShader(device, ID3D10Blob_GetBufferPointer(code), ID3D10Blob_GetBufferSize(code), NULL, &vertexShader));
        ID3D10Blob_Release(code);
    }

    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        if (resized())
            CHECK(IDXGISwapChain_ResizeBuffers(swapchain, 0, WIDTH, HEIGHT, DXGI_FORMAT_UNKNOWN, 0));
        const D3D11_RECT top    = {0, 0, WIDTH, HEIGHT / 2};
        const D3D11_RECT bottom = {0, HEIGHT / 2, WIDTH, HEIGHT};
        // with the flip model, buffer 0 is always the current back buffer
        ID3D11Texture2D*        backBuffer = NULL;
        ID3D11RenderTargetView* view       = NULL;
        CHECK(IDXGISwapChain_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void**) &backBuffer));
        CHECK(ID3D11Device_CreateRenderTargetView(device, (ID3D11Resource*) backBuffer, NULL, &view));
        ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, RED, &top, 1);
        ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, BLUE, &bottom, 1);
        if (drawLines)
        {
            static const float BLACK[4] = {0, 0, 0, 1}, WHITE[4] = {1, 1, 1, 1};
            D3D11_RECT         lines[256];
            ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, BLACK, &bottom, 1);
            for (int x = 0, count = 0; x + 1 < WIDTH; x += 2)
            {
                lines[count++] = (D3D11_RECT) {x, HEIGHT / 2, x + 1, HEIGHT};
                if (count == 256 || x + 3 >= WIDTH)
                {
                    ID3D11DeviceContext1_ClearView(context1, (ID3D11View*) view, WHITE, lines, count);
                    count = 0;
                }
            }
        }
        if (drawDepth)
        {
            const D3D11_VIEWPORT viewport = {0, 0, WIDTH, HEIGHT, 0, 1};
            ID3D11DeviceContext_OMSetRenderTargets(context, 1, &view, depthView);
            ID3D11DeviceContext_RSSetViewports(context, 1, &viewport);
            ID3D11DeviceContext_VSSetShader(context, vertexShader, NULL, 0);
            ID3D11DeviceContext_IASetPrimitiveTopology(context, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D11DeviceContext_ClearDepthStencilView(context, depthView, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, 0.25f, 0);
            ID3D11DeviceContext_Draw(context, SCENE_VERTICES, 0);
            // while it is bound: DXVK clears it in the middle of its render pass
            ID3D11DeviceContext_ClearDepthStencilView(context, depthView, D3D11_CLEAR_DEPTH, 1.0f, 0);
            ID3D11DeviceContext_Draw(context, WEAPON_VERTICES, 0);
        }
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

    ID3D12RootSignature*        rootSignature = NULL;
    ID3D12PipelineState*        pipeline      = NULL;
    D3D12_CPU_DESCRIPTOR_HANDLE depthHandle   = {0};
    if (drawDepth)
    {
        D3D12_HEAP_PROPERTIES heapProperties = {0};
        heapProperties.Type                  = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC depthDesc        = {0};
        depthDesc.Dimension                  = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        depthDesc.Width                      = WIDTH;
        depthDesc.Height                     = HEIGHT;
        depthDesc.DepthOrArraySize           = 1;
        depthDesc.MipLevels                  = 1;
        depthDesc.Format                     = DXGI_FORMAT_D32_FLOAT;
        depthDesc.SampleDesc.Count           = 1;
        depthDesc.Flags                      = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        ID3D12Resource* depth                = NULL;
        CHECK(ID3D12Device_CreateCommittedResource(
            device, &heapProperties, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, NULL, &IID_ID3D12Resource, (void**) &depth));
        heapDesc.Type                   = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        heapDesc.NumDescriptors         = 1;
        ID3D12DescriptorHeap* depthHeap = NULL;
        CHECK(ID3D12Device_CreateDescriptorHeap(device, &heapDesc, &IID_ID3D12DescriptorHeap, (void**) &depthHeap));
        depthHeap->lpVtbl->GetCPUDescriptorHandleForHeapStart(depthHeap, &depthHandle);
        ID3D12Device_CreateDepthStencilView(device, depth, NULL, depthHandle);

        D3D12_ROOT_SIGNATURE_DESC rootDesc = {0};
        ID3DBlob*                 root     = NULL;
        CHECK(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &root, NULL));
        CHECK(ID3D12Device_CreateRootSignature(
            device, 0, ID3D10Blob_GetBufferPointer(root), ID3D10Blob_GetBufferSize(root), &IID_ID3D12RootSignature, (void**) &rootSignature));
        ID3DBlob*                          code         = compileVertexShader();
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc = {0};
        pipelineDesc.pRootSignature                     = rootSignature;
        pipelineDesc.VS.pShaderBytecode                 = ID3D10Blob_GetBufferPointer(code);
        pipelineDesc.VS.BytecodeLength                  = ID3D10Blob_GetBufferSize(code);
        pipelineDesc.SampleMask                         = ~0u;
        pipelineDesc.RasterizerState.FillMode           = D3D12_FILL_MODE_SOLID;
        pipelineDesc.RasterizerState.CullMode           = D3D12_CULL_MODE_NONE;
        pipelineDesc.DepthStencilState.DepthEnable      = TRUE;
        pipelineDesc.DepthStencilState.DepthWriteMask   = D3D12_DEPTH_WRITE_MASK_ALL;
        pipelineDesc.DepthStencilState.DepthFunc        = D3D12_COMPARISON_FUNC_LESS;
        pipelineDesc.PrimitiveTopologyType              = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipelineDesc.DSVFormat                          = DXGI_FORMAT_D32_FLOAT;
        pipelineDesc.SampleDesc.Count                   = 1;
        CHECK(ID3D12Device_CreateGraphicsPipelineState(device, &pipelineDesc, &IID_ID3D12PipelineState, (void**) &pipeline));
    }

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
        if (drawDepth)
        {
            const D3D12_VIEWPORT viewport = {0, 0, WIDTH, HEIGHT, 0, 1};
            const D3D12_RECT     all      = {0, 0, WIDTH, HEIGHT};
            ID3D12GraphicsCommandList_OMSetRenderTargets(list, 0, NULL, FALSE, &depthHandle);
            ID3D12GraphicsCommandList_RSSetViewports(list, 1, &viewport);
            ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &all);
            ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, rootSignature);
            ID3D12GraphicsCommandList_SetPipelineState(list, pipeline);
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12GraphicsCommandList_ClearDepthStencilView(list, depthHandle, D3D12_CLEAR_FLAG_DEPTH, 0.25f, 0, 0, NULL);
            ID3D12GraphicsCommandList_DrawInstanced(list, SCENE_VERTICES, 1, 0, 0);
            ID3D12GraphicsCommandList_ClearDepthStencilView(list, depthHandle, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, NULL);
            ID3D12GraphicsCommandList_DrawInstanced(list, WEAPON_VERTICES, 1, 0, 0);
        }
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

static void fill(int x, int y, int width, int height, float r, float g, float b)
{
    glScissor(x, y, width, height);
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static int samples, gammaRamp;

static void runOpenGL(HWND window, int frames)
{
    HDC                   dc     = GetDC(window);
    PIXELFORMATDESCRIPTOR format = {sizeof(format), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    int                   number = ChoosePixelFormat(dc, &format);
    if (samples)
    {
        // the function for it comes from a context of another window
        HWND other   = CreateWindowA("dxtest", "other", WS_POPUP, 0, 0, 8, 8, NULL, NULL, GetModuleHandleA(NULL), NULL);
        HDC  otherDC = GetDC(other);
        SetPixelFormat(otherDC, number, &format);
        HGLRC otherContext = wglCreateContext(otherDC);
        wglMakeCurrent(otherDC, otherContext);
        BOOL(WINAPI * choose)(HDC, const int*, const FLOAT*, UINT, int*, UINT*) = (void*) wglGetProcAddress("wglChoosePixelFormatARB");
        const int wanted[] = {0x2001, 1, 0x2010, 1, 0x2011, 1, 0x2013, 0x202B, 0x2014, 32, 0x2041, 1, 0x2042, samples, 0};
        UINT      count    = 0;
        if (!choose || !choose(dc, wanted, NULL, 1, &number, &count) || !count)
            printf("no multisampled window\n");
        wglMakeCurrent(NULL, NULL);
        wglDeleteContext(otherContext);
        DestroyWindow(other);
    }
    SetPixelFormat(dc, number, &format);
    HGLRC context = wglCreateContext(dc);
    if (!context || !wglMakeCurrent(dc, context))
    {
        printf("no OpenGL context: %lu\n", GetLastError());
        exit(1);
    }
    printf("adapter: %s\n", (const char*) glGetString(GL_RENDERER));
    if (gammaRamp)
    {
        static WORD ramp[3][256];
        for (int i = 0; i < 256; i++)
            ramp[0][i] = ramp[1][i] = ramp[2][i] = (WORD) min(65535, i * 257 * 5 / 4);
        printf("gamma: %d\n", SetDeviceGammaRamp(dc, ramp));
    }
    int    viewport[4] = {0};
    GLenum error       = 0;
    glGetIntegerv(GL_VIEWPORT, viewport);
    printf("viewport: %d,%d %dx%d\n", viewport[0], viewport[1], viewport[2], viewport[3]);
    for (int frame = 0; frame < frames && pumpMessages(); frame++)
    {
        resized();
        glViewport(0, 0, WIDTH, HEIGHT);
        glEnable(GL_SCISSOR_TEST);
        fill(0, HEIGHT - HEIGHT / 2, WIDTH, HEIGHT / 2, 0.8f, 0.2f, 0.2f);
        fill(0, 0, WIDTH, HEIGHT - HEIGHT / 2, 0.2f, 0.2f, 0.8f);
        for (int x = 0; drawLines && x < WIDTH; x++)
            fill(x, 0, 1, HEIGHT - HEIGHT / 2, x % 2 ? 0.0f : 1.0f, x % 2 ? 0.0f : 1.0f, x % 2 ? 0.0f : 1.0f);
        glDisable(GL_SCISSOR_TEST);
        // the picture is what was drawn
        unsigned char pixel[4] = {0};
        if (!samples)
        {
            glReadPixels(WIDTH - 1, HEIGHT - 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            if (pixel[0] != 204 || pixel[1] != 51)
                printf("wrong: %d,%d,%d\n", pixel[0], pixel[1], pixel[2]);
        }
        if (!error && (error = glGetError()) != 0)
            printf("error: 0x%x\n", error);
        SwapBuffers(dc);
        frameDone(frame);
    }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(context);
    ReleaseDC(window, dc);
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

// ends the program while the main thread draws, as games do that are quit in a menu: Windows and Wine end the other threads
// where they are
static DWORD WINAPI exitThread(void* milliseconds)
{
    Sleep((DWORD) (ULONG_PTR) milliseconds);
    printf("exit\n");
    fflush(stdout);
    ExitProcess(0);
    return 0;
}

// the resolutions that the monitors say they have (their EDID, in the registry)
static void printMonitors(void)
{
    HKEY  kinds, monitors, settings;
    char  kind[256], monitor[256], path[600];
    DWORD length = sizeof(kind);
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "System\\CurrentControlSet\\Enum\\DISPLAY", 0, KEY_READ, &kinds))
        return;
    for (DWORD i = 0; !RegEnumKeyExA(kinds, i, kind, &length, NULL, NULL, NULL, NULL); i++, length = sizeof(kind))
    {
        if (RegOpenKeyExA(kinds, kind, 0, KEY_READ, &monitors))
            continue;
        length = sizeof(monitor);
        for (DWORD j = 0; !RegEnumKeyExA(monitors, j, monitor, &length, NULL, NULL, NULL, NULL); j++, length = sizeof(monitor))
        {
            BYTE  edid[1024];
            DWORD bytes = sizeof(edid);
            snprintf(path, sizeof(path), "%s\\Device Parameters", monitor);
            if (RegOpenKeyExA(monitors, path, 0, KEY_READ, &settings))
                continue;
            if (!RegQueryValueExA(settings, "EDID", NULL, NULL, edid, &bytes) && bytes >= 128)
                printf("monitor: %dx%d\n", edid[56] | (edid[58] & 0xF0) << 4, edid[59] | (edid[61] & 0xF0) << 4);
            RegCloseKey(settings);
        }
        RegCloseKey(monitors);
    }
    RegCloseKey(kinds);
}

// where the screens are
static BOOL CALLBACK printScreen(HMONITOR monitor, HDC dc, LPRECT at, LPARAM unused)
{
    (void) monitor, (void) dc, (void) unused;
    printf(" %ldx%ld at %ld,%ld", at->right - at->left, at->bottom - at->top, at->left, at->top);
    return TRUE;
}

int main(int argc, char** argv)
{
    const char* api    = "d3d11";
    int         exitAfter = 0;
    int         frames = 300;
    int         faults = 0;
    int         fullscreen = 0;
    const char* windowKind = "";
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
        else if (!strcmp(argv[i], "--depth"))
            drawDepth = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--lines"))
            drawLines = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--size"))
        {
            // the desktop's: like a game in borderless fullscreen
            if (sscanf(argv[i + 1], "%dx%d", &WIDTH, &HEIGHT) != 2)
            {
                WIDTH  = GetSystemMetrics(SM_CXSCREEN);
                HEIGHT = GetSystemMetrics(SM_CYSCREEN);
            }
            printf("size: %dx%d\n", WIDTH, HEIGHT);
        }
        else if (!strcmp(argv[i], "--exit"))
            exitAfter = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--fullscreen"))
            fullscreen = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--window"))
            windowKind = argv[i + 1];
        else if (!strcmp(argv[i], "--follow"))
            follow = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--samples"))
            samples = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--gamma"))
            gammaRamp = atoi(argv[i + 1]);
        else if (!strcmp(argv[i], "--resolutions") && atoi(argv[i + 1]))
        {
            DEVMODEA mode = {0};
            mode.dmSize   = sizeof(mode);
            printf("resolutions:");
            for (DWORD number = 0, width = 0, height = 0; EnumDisplaySettingsA(NULL, number, &mode); number++)
            {
                if (mode.dmPelsWidth != width || mode.dmPelsHeight != height)
                    printf(" %lux%lu", mode.dmPelsWidth, mode.dmPelsHeight);
                width  = mode.dmPelsWidth;
                height = mode.dmPelsHeight;
            }
            printf("\n");
            printMonitors();
        }
    }

    if (fullscreen)
    {
        // like a game in fullscreen at a lower resolution than the desktop's
        DEVMODEA mode     = {0};
        mode.dmSize       = sizeof(mode);
        mode.dmPelsWidth  = WIDTH;
        mode.dmPelsHeight = HEIGHT;
        mode.dmFields     = DM_PELSWIDTH | DM_PELSHEIGHT;
        const LONG result = ChangeDisplaySettingsA(&mode, CDS_FULLSCREEN);
        printf("display mode: %s\n", result == DISP_CHANGE_SUCCESSFUL ? "changed" : "not changed");
    }
    WNDCLASSA windowClass     = {0};
    windowClass.lpfnWndProc   = windowProc;
    windowClass.hInstance     = GetModuleHandleA(NULL);
    windowClass.lpszClassName = "dxtest";
    RegisterClassA(&windowClass);
    HWND window = NULL;
    if (!strcmp(windowKind, "fixed") || !strcmp(windowKind, "resizable"))
    {
        const DWORD style = strcmp(windowKind, "fixed") ? WS_OVERLAPPEDWINDOW : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
        RECT        rect  = {0, 0, WIDTH, HEIGHT};
        windowed          = 1;
        AdjustWindowRect(&rect, style, FALSE);
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        window = CreateWindowA("dxtest", "dxtest window", style | WS_VISIBLE, max(0, (GetSystemMetrics(SM_CXSCREEN) - width) / 2), max(0, (GetSystemMetrics(SM_CYSCREEN) - height) / 2), width,
                               height, NULL, NULL, windowClass.hInstance, NULL);
    }
    else
    {
        window = CreateWindowA("dxtest", "dxtest", WS_POPUP | WS_VISIBLE, 0, 0, WIDTH, HEIGHT, NULL, NULL, windowClass.hInstance, NULL);
    }
    gameWindow = window;
    printf("api: %s\n", api);
    fflush(stdout);
    if (exitAfter)
        CloseHandle(CreateThread(NULL, 0, exitThread, (void*) (ULONG_PTR) exitAfter, 0, NULL));
    HANDLE thread = faults ? CreateThread(NULL, 0, faultThread, NULL, 0, NULL) : NULL;

    if (!strcmp(api, "d3d9"))
        runD3D9(window, frames);
    else if (!strcmp(api, "d3d11"))
        runD3D11(window, frames);
    else if (!strcmp(api, "d3d12"))
        runD3D12(window, frames);
    else if (!strcmp(api, "opengl"))
        runOpenGL(window, frames);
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
    RECT  client = {0};
    POINT origin = {0, 0};
    GetClientRect(window, &client);
    ClientToScreen(window, &origin);
    printf("last: %ldx%ld at %ld,%ld, picture %dx%d\n", client.right, client.bottom, origin.x, origin.y, WIDTH, HEIGHT);
    printf("screens:");
    EnumDisplayMonitors(NULL, NULL, printScreen, 0);
    printf("\n");
    DestroyWindow(window);
    printf("frames done\n");
    return 0;
}
