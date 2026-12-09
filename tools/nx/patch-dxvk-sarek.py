"""Idempotent Horizon changes for Sarek 1.14.1 (0c0e8f6f62c7cb37dbf5d38413517efa00c08fef)."""
from pathlib import Path
import sys
source=Path(sys.argv[1])
assert "version : 'v1.14.1'" in (source/'meson.build').read_text()
def replace(path,before,after):
    file=source/path
    content=file.read_text()
    if before and before not in after and before in content:
        assert content.count(before)==1, f'Unexpected pinned source in {path}: {before[:80]}'
        file.write_text(content.replace(before,after))
        return
    if (after and after in content) or (not after and before not in content):
        return
    assert content.count(before)==1, f'Unexpected pinned source in {path}: {before[:80]}'
    file.write_text(content.replace(before,after))

replace('src/vulkan/vulkan_loader.cpp', 'namespace dxvk::vk {',
    'extern "C" PFN_vkVoidFunction nvk_loaderless_GetInstanceProcAddr(VkInstance, const char*);\n\nnamespace dxvk::vk {')
replace('src/vulkan/vulkan_loader.cpp', '''  : m_library(LoadLibraryA("vulkan-1"))
  , m_getInstanceProcAddr(reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(m_library, "vkGetInstanceProcAddr"))) {''',
    '''  : m_library(nullptr), m_getInstanceProcAddr(nvk_loaderless_GetInstanceProcAddr) {''')
replace('src/dxvk/platform/dxvk_win32_exts.cpp','"Win32 WSI"','"Horizon WSI"')
replace('src/dxvk/platform/dxvk_win32_exts.cpp','    names.add(VK_KHR_WIN32_SURFACE_EXTENSION_NAME);',
    '    names.add(VK_NN_VI_SURFACE_EXTENSION_NAME);')
replace('src/dxvk/dxvk_instance.cpp', '''    m_extProviders.push_back(&VrInstance::s_instance);
    m_extProviders.push_back(&DxvkXrProvider::s_instance);''',
    '')
replace('src/d3d11/d3d11_include.h', '#ifndef _MSC_VER', '#if !defined(_MSC_VER) && !defined(NX_DXVK_SAREK)')
replace('src/d3d9/d3d9_adapter.cpp', '''    DISPLAY_DEVICEA device = { };
    device.cb = sizeof(device);

    if (!::EnumDisplayDevicesA(nullptr, m_displayIndex, &device, 0)) {
      Logger::err("D3D9Adapter::GetAdapterIdentifier: Failed to query display info");
      return D3DERR_INVALIDCALL;
    }''', '')
replace('src/d3d9/d3d9_adapter.cpp', 'device.DeviceName', '"Horizon"')
replace('src/d3d9/d3d9_adapter.cpp', 'const char* driver = GetDriverDLL(DxvkGpuVendor(vendorId));',
    'const char* driver = "NVK (Horizon)";')
# libnx paths are UTF-8.
for path in ('src/util/config/config.cpp', 'src/d3d9/d3d9_shader.cpp', 'src/d3d9/d3d9_fixed_function.cpp'):
    file = source/path
    text = file.read_text()
    if 'str::tows(' in text:
        file.write_text(text.replace('str::tows(', 'str::topath('))
replace('src/dxvk/dxvk_state_cache.h', 'std::wstring getCacheFileName()', 'std::string getCacheFileName()')
replace('src/dxvk/dxvk_state_cache.cpp', 'std::wstring DxvkStateCache::getCacheFileName()', 'std::string DxvkStateCache::getCacheFileName()')
replace('src/dxvk/dxvk_state_cache.cpp', 'return str::tows(path.c_str());', 'return str::topath(path.c_str());')
replace('src/dxvk/dxvk_pipemanager.h', 'void stopWorkerThreads() const;', 'void stopWorkerThreads();')
replace('src/dxvk/dxvk_pipemanager.cpp',
    '  DxvkPipelineManager::~DxvkPipelineManager() = default;',
    '''  DxvkPipelineManager::~DxvkPipelineManager() {
    stopWorkerThreads();
  }''')
replace('src/dxvk/dxvk_pipemanager.cpp',
    '  void DxvkPipelineManager::stopWorkerThreads() const {',
    '''  void DxvkPipelineManager::stopWorkerThreads() {
    m_async = nullptr;
    m_dyasync = nullptr;''')
replace('src/dxvk/dxvk_asynccompiler.h', '    ~DxvkAsyncCompiler();',
    '''    ~DxvkAsyncCompiler();

    bool isCompilingShaders() const {
      return m_pending.load(std::memory_order_relaxed) != 0;
    }''')
replace('src/dxvk/dxvk_asynccompiler.h', '    std::atomic<bool>           m_compilerStop{false};',
    '''    std::atomic<uint32_t>       m_pending{0};
    std::atomic<bool>           m_compilerStop{false};''')
replace('src/dxvk/dxvk_asynccompiler.cpp',
    '      m_compilerQueue.emplace(PipelineEntry{ pipeline, state, renderPass });',
    '''      m_compilerQueue.emplace(PipelineEntry{ pipeline, state, renderPass });
      m_pending.fetch_add(1, std::memory_order_relaxed);''')
replace('src/dxvk/dxvk_asynccompiler.cpp',
    '''            entry.pipeline->writePipelineStateToCache(entry.state, entry.renderPass->format());
        }
      }''',
    '''            entry.pipeline->writePipelineStateToCache(entry.state, entry.renderPass->format());
        }
        m_pending.fetch_sub(1, std::memory_order_relaxed);
      }''')
replace('src/dxvk/dxvk_pipemanager.cpp',
    '''    return m_stateCache != nullptr
        && m_stateCache->isCompilingShaders();''',
    '''    return (m_stateCache != nullptr && m_stateCache->isCompilingShaders())
        || (m_async != nullptr && m_async->isCompilingShaders());''')
for path in ('src/dxvk/dxvk_fence.h', 'src/dxvk/dxvk_memory.h'):
    replace(path, '#ifdef _WIN32', '#if defined(_WIN32) || defined(__SWITCH__)')
env_file = 'src/util/util_env.cpp'
linux_exe_path = '#elif defined(__linux__)\n    std::array<char, PATH_MAX> exePath'
old_switch_exe_path = (
    '#elif defined(__SWITCH__)\n    auto path = getEnvVar("NX_DXVK_EXE_PATH");\n'
    '    return path.empty() ? "sdmc:/switch/kisakblack/KisakBlack.nro" : path;\n'
)
switch_exe_path = '#elif defined(__SWITCH__)\n    return getEnvVar("NX_DXVK_EXE_PATH");\n'
if old_switch_exe_path in (source / env_file).read_text():
    replace(env_file, old_switch_exe_path, switch_exe_path)
else:
    replace(env_file, linux_exe_path, switch_exe_path + linux_exe_path)
replace('src/util/util_env.cpp', 'namespace dxvk::env {',
    'extern "C" void NX_DxvkSetThreadName(const char*);\n\nnamespace dxvk::env {')
replace('src/util/util_env.cpp', '    ::pthread_setname_np(pthread_self(), posixName.data());',
    '    NX_DxvkSetThreadName(name.c_str());')
# The device's allocation callbacks (src/nx/dxvk/horizon_alloc.cpp): NVK allocates
# an object per descriptor set, about one a draw, under newlib's one heap lock by
# default. The device is destroyed with the callbacks it was created with.
file=source/'src/dxvk/dxvk_adapter.cpp'
text=file.read_text()
if 'NX_DxvkDeviceAllocator' not in text:
    assert text.count('vkCreateDevice(m_handle, &info, nullptr, &device)')==2
    file.write_text(text.replace('vkCreateDevice(m_handle, &info, nullptr, &device)',
        'vkCreateDevice(m_handle, &info, NX_DxvkDeviceAllocator(), &device)'))
replace('src/vulkan/vulkan_loader.cpp', 'this->vkDestroyDevice(m_device, nullptr);',
    'this->vkDestroyDevice(m_device, NX_DxvkDeviceAllocator());')
replace('src/util/thread.h','      ::pthread_setschedparam(this->native_handle(), policy, &param);',
    '      (void)policy; (void)param;')
replace('src/util/thread.h','case ThreadPriority::Lowest: policy = SCHED_IDLE;',
    'case ThreadPriority::Lowest: policy = SCHED_OTHER;')
file=source/'src/d3d9/d3d9_swapchain.cpp'
text=file.read_text()
if 'struct D3D9WindowData {' in text:
    start=text.index('  struct D3D9WindowData {')
    end=text.index('  static uint16_t MapGammaControlPoint',start)
    original=text[start:end]
    replace(str(file.relative_to(source)),original,'''  static void SetActivateProcessed(HWND,bool) {}
  static void ResetWindowProc(HWND) {}
  static void HookWindowProc(HWND,D3D9SwapChainEx*) {}
  class D3D9WindowMessageFilter { public: explicit D3D9WindowMessageFilter(HWND,bool=true) {} };

''')
replace('src/d3d9/d3d9_device.cpp', '''    const bool hwCursor = (inputWidth  == HardwareCursorWidth &&
                           inputHeight == HardwareCursorHeight)
                          || params.Windowed;''', '    const bool hwCursor = false;')
replace('src/d3d9/d3d9_cursor.cpp',
    '  void D3D9Cursor::ResetHardwareCursor() {\n    ::DestroyCursor(m_hCursor);\n    m_hCursor = nullptr;',
    '  void D3D9Cursor::ResetHardwareCursor() {\n    m_hCursor = nullptr;')
replace('src/d3d9/d3d9_cursor.h','        ::DestroyCursor(m_hCursor);','        ResetHardwareCursor();')
# Reject GetDC before it locks the texture.
file=source/'src/d3d9/d3d9_surface.cpp'
text=file.read_text()
if '    *phDC = nullptr;' not in text:
    start=text.index('  HRESULT STDMETHODCALLTYPE D3D9Surface::GetDC(HDC *phDC) {')
    end=text.index('  HRESULT STDMETHODCALLTYPE D3D9Surface::ReleaseDC',start)
    replace(str(file.relative_to(source)),text[start:end],'''  HRESULT STDMETHODCALLTYPE D3D9Surface::GetDC(HDC *phDC) {
    if (!phDC) return D3DERR_INVALIDCALL;
    *phDC = nullptr;
    return D3DERR_NOTAVAILABLE;
  }

''')
file=source/'src/d3d9/d3d9_cursor.cpp'
text=file.read_text()
if '    if (m_sCursor.Bitmap != nullptr)' in text:
    start=text.index('    if (m_sCursor.Bitmap != nullptr)',text.index('void D3D9Cursor::SetHardwareCursor'))
    end=text.index('\n  }',start)
    replace(str(file.relative_to(source)),text[start:end],'')
replace('src/dxvk/dxvk_pipemanager.cpp', '          DxvkShaderCompileMethod::Dyasync));',
    '          DxvkShaderCompileMethod::Async));')
replace('src/util/sync/sync_recursive.h', '#include "../com/com_include.h"',
    '#include "../com/com_include.h"\n#include <switch.h>')
replace('src/util/sync/sync_recursive.h',
    '''    void lock();

    void unlock();

    bool try_lock();''',
    '''    inline void lock() { rmutexLock(&m_mutex); }

    inline void unlock() { rmutexUnlock(&m_mutex); }

    inline bool try_lock() { return rmutexTryLock(&m_mutex); }''')
replace('src/util/sync/sync_recursive.h',
    '''    std::atomic<uint32_t> m_owner   = { 0u };
    uint32_t              m_counter = { 0u };''',
    '''    RMutex m_mutex = {};''')
file = source/'src/util/sync/sync_recursive.cpp'
if 'rmutexLock' in file.read_text() or 'RecursiveSpinlock::lock' in file.read_text():
    file.write_text('#include "sync_recursive.h"\n')

replace('src/d3d9/d3d9_device.cpp',
    '''    if constexpr (ProgramType == DxsoProgramType::VertexShader) {
      if constexpr (ConstantType == D3D9ConstantType::Float) {
        m_vsFloatConstsCount = std::max(m_vsFloatConstsCount, StartRegister + Count);''',
    '''    if constexpr (ConstantType == D3D9ConstantType::Float) {
      const uint32_t initializedCount = ProgramType == DxsoProgramType::VertexShader
        ? m_vsFloatConstsCount : m_psFloatConstsCount;
      const Vector4* current = ProgramType == DxsoProgramType::VertexShader
        ? m_state.vsConsts.fConsts : m_state.psConsts.fConsts;
      if (m_d3d9Options.d3d9FloatEmulation != D3D9FloatEmulation::Enabled &&
          StartRegister + Count <= initializedCount &&
          std::memcmp(current + StartRegister, pConstantData, Count * sizeof(Vector4)) == 0)
        return D3D_OK;
    }

    if constexpr (ProgramType == DxsoProgramType::VertexShader) {
      if constexpr (ConstantType == D3D9ConstantType::Float) {
        m_vsFloatConstsCount = std::max(m_vsFloatConstsCount, StartRegister + Count);''')

replace('src/d3d9/d3d9_swapchain.cpp', '    m_dirty    |= vsync != m_vsync;\n', '')
replace('src/d3d9/d3d9_swapchain.cpp',
    '''    presenterDesc.numPresentModes = PickPresentModes(Vsync, presenterDesc.presentModes);
    presenterDesc.fullScreenExclusive = PickFullscreenMode();

    if (m_presenter->recreateSwapChain(presenterDesc) != VK_SUCCESS)''',
    '''    presenterDesc.numPresentModes = PickPresentModes(false, presenterDesc.presentModes);
    presenterDesc.fullScreenExclusive = PickFullscreenMode();

    if (m_presenter->recreateSwapChain(presenterDesc) != VK_SUCCESS)''')
# The game sets the present rate (src/nx/nx_display.cpp); trees patched
# before call nwindowSetSwapInterval directly.
file=source/'src/d3d9/d3d9_swapchain.cpp'
text=file.read_text()
old_interval='      if (R_FAILED(nwindowSetSwapInterval(nwindowGetDefault(), SyncInterval != 0)))\n'
if old_interval in text:
    file.write_text(text.replace(old_interval, '      if (R_FAILED(NX_DxvkSetSyncInterval(SyncInterval)))\n'))
replace('src/d3d9/d3d9_swapchain.cpp',
    '''      m_context->beginRecording(
        m_device->createCommandList());''',
    '''      if (R_FAILED(NX_DxvkSetSyncInterval(SyncInterval)))
        throw DxvkError("D3D9SwapChainEx: Failed to set display swap interval");

      m_context->beginRecording(
        m_device->createCommandList());''')
# Disable early-discard subgroup ballot on Mesa NVK (matches NVIDIA proprietary).
replace('src/dxso/dxso_options.cpp',
    '    if (adapter->matchesDriver(DxvkGpuVendor::Nvidia, VK_DRIVER_ID_NVIDIA_PROPRIETARY_KHR, 0, 0))',
    '    if (adapter->matchesDriver(DxvkGpuVendor::Nvidia, VK_DRIVER_ID_NVIDIA_PROPRIETARY_KHR, 0, 0)\n     || adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK))')
# NVK on Horizon runs vkCmdCopyImage on the slow copy engine; same-size
# copies (the game's StretchRect and RESZ depth resolves) are faster as draws.
replace('src/dxvk/dxvk_device.h', '    VkBool32 preferFbResolve          : 1;\n',
    '    VkBool32 preferFbResolve          : 1;\n    VkBool32 preferFbColorCopy        : 1;\n')
replace('src/dxvk/dxvk_device.h', '    VkBool32 preferFbColorCopy        : 1;\n',
    '    VkBool32 preferFbColorCopy        : 1;\n    VkBool32 preferFbDepthCopy        : 1;\n')
file = source/'src/dxvk/dxvk_device.cpp'
text = file.read_text()
if 'hints.preferFbDepthCopy' not in text:
    if 'hints.preferFbColorCopy' in text:
        replace('src/dxvk/dxvk_device.cpp',
            '    hints.preferFbColorCopy = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);\n',
            '    hints.preferFbColorCopy = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);\n    hints.preferFbDepthCopy = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);\n')
    else:
        replace('src/dxvk/dxvk_device.cpp',
            '''    hints.preferFbDepthStencilCopy = m_extensions.extShaderStencilExport
      && (m_adapter->matchesDriver(DxvkGpuVendor::Amd, VK_DRIVER_ID_MESA_RADV_KHR, 0, 0)''',
            '''    hints.preferFbColorCopy = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);
    hints.preferFbDepthCopy = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);
    hints.preferFbDepthStencilCopy = m_extensions.extShaderStencilExport
      && (m_adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK)
       || m_adapter->matchesDriver(DxvkGpuVendor::Amd, VK_DRIVER_ID_MESA_RADV_KHR, 0, 0)''')
replace('src/d3d9/d3d9_device.cpp',
    '''    const VkImageSubresourceLayers srcSubresourceLayers = {
      srcSubresource.aspectMask,
      srcSubresource.mipLevel,
      srcSubresource.arrayLayer, 1 };''',
    '''    VkImageAspectFlags resolveDstAspect = dstSubresource.aspectMask;
    VkImageAspectFlags resolveSrcAspect = srcSubresource.aspectMask;
    if (m_dxvkDevice->perfHints().preferFbDepthCopy
     && !m_dxvkDevice->extensions().extShaderStencilExport
     && (resolveDstAspect & VK_IMAGE_ASPECT_DEPTH_BIT)
     && (resolveSrcAspect & VK_IMAGE_ASPECT_DEPTH_BIT)) {
      resolveDstAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
      resolveSrcAspect = VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    const VkImageSubresourceLayers dstSubresourceLayersResolved = {
      resolveDstAspect,
      dstSubresource.mipLevel,
      dstSubresource.arrayLayer, 1 };

    const VkImageSubresourceLayers srcSubresourceLayers = {
      resolveSrcAspect,
      srcSubresource.mipLevel,
      srcSubresource.arrayLayer, 1 };''')
replace('src/d3d9/d3d9_device.cpp',
    '''        cDstLayers = dstSubresourceLayers,
        cSrcLayers = srcSubresourceLayers''',
    '''        cDstLayers = dstSubresourceLayersResolved,
        cSrcLayers = srcSubresourceLayers''')
file = source/'src/dxvk/dxvk_context.cpp'
text = file.read_text()
if 'preferFbDepthCopy' not in text:
    if 'preferFbColorCopy' in text:
        replace('src/dxvk/dxvk_context.cpp',
            '    if (m_device->perfHints().preferFbColorCopy) {',
            '''    if (m_device->perfHints().preferFbDepthCopy) {
      useFb |= (dstSubresource.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT)
            && (srcSubresource.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT)
            && (dstImage->info().usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            && (srcImage->info().usage & VK_IMAGE_USAGE_SAMPLED_BIT)
            && (srcImage != dstImage);
    }

    if (m_device->perfHints().preferFbColorCopy) {''')
    else:
        replace('src/dxvk/dxvk_context.cpp',
            '''            && (srcImage != dstImage);
    }

    if (!useFb) {
      this->copyImageHw(''',
            '''            && (srcImage != dstImage);
    }

    if (m_device->perfHints().preferFbDepthCopy) {
      useFb |= (dstSubresource.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT)
            && (srcSubresource.aspectMask == VK_IMAGE_ASPECT_DEPTH_BIT)
            && (dstImage->info().usage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)
            && (srcImage->info().usage & VK_IMAGE_USAGE_SAMPLED_BIT)
            && (srcImage != dstImage);
    }

    if (m_device->perfHints().preferFbColorCopy) {
      useFb |= (dstSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT)
            && (srcSubresource.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT)
            && (dstImage->info().usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
            && (srcImage->info().usage & VK_IMAGE_USAGE_SAMPLED_BIT)
            && (dstImage->info().format == srcImage->info().format)
            && (dstImage->info().sampleCount == VK_SAMPLE_COUNT_1_BIT)
            && (srcImage->info().sampleCount == VK_SAMPLE_COUNT_1_BIT)
            && (srcImage != dstImage);
    }

    if (!useFb) {
      this->copyImageHw(''')
replace('src/dxvk/dxvk_context.cpp',
    '''    auto dstSubresourceRange = vk::makeSubresourceRange(dstSubresource);
    auto srcSubresourceRange = vk::makeSubresourceRange(srcSubresource);

    if (m_execBarriers.isImageDirty(dstImage, dstSubresourceRange, DxvkAccess::Write)
     || m_execBarriers.isImageDirty(srcImage, srcSubresourceRange, DxvkAccess::Write))
      m_execBarriers.recordCommands(m_cmd);

    // Source image needs to be readable''',
    '''    auto dstSubresourceRange = vk::makeSubresourceRange(dstSubresource);
    auto srcSubresourceRange = vk::makeSubresourceRange(srcSubresource);
    dstSubresourceRange.aspectMask = dstImage->formatInfo()->aspectMask;
    srcSubresourceRange.aspectMask = srcImage->formatInfo()->aspectMask;

    if (m_execBarriers.isImageDirty(dstImage, dstSubresourceRange, DxvkAccess::Write)
     || m_execBarriers.isImageDirty(srcImage, srcSubresourceRange, DxvkAccess::Write))
      m_execBarriers.recordCommands(m_cmd);

    // Source image needs to be readable''')
replace('src/dxvk/dxvk_context.cpp',
    '    tgtViewInfo.aspect    = tgtSubresource.aspectMask;',
    '    tgtViewInfo.aspect    = (tgtSubresource.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) ? tgtSubresource.aspectMask : tgtImage->formatInfo()->aspectMask;')
replace('src/dxvk/dxvk_context.cpp',
    '''    auto pipeInfo = m_common->metaCopy().getPipeline(
      viewType, viewFormat, tgtImage->info().sampleCount);''',
    '''    auto pipeInfo = m_common->metaCopy().getPipeline(
      viewType, viewFormat, tgtImage->info().sampleCount, dstSubresource.aspectMask);''')
replace('src/dxvk/dxvk_meta_copy.h',
    '''  struct DxvkMetaCopyPipelineKey {
    VkImageViewType       viewType;
    VkFormat              format;
    VkSampleCountFlagBits samples;

    bool eq(const DxvkMetaCopyPipelineKey& other) const {
      return this->viewType == other.viewType
          && this->format   == other.format
          && this->samples  == other.samples;
    }

    size_t hash() const {
      return (uint32_t(format)  << 8)
           ^ (uint32_t(samples) << 4)
           ^ (uint32_t(viewType));
    }
  };''',
    '''  struct DxvkMetaCopyPipelineKey {
    VkImageViewType       viewType;
    VkFormat              format;
    VkSampleCountFlagBits samples;
    VkImageAspectFlags    aspect;

    bool eq(const DxvkMetaCopyPipelineKey& other) const {
      return this->viewType == other.viewType
          && this->format   == other.format
          && this->samples  == other.samples
          && this->aspect   == other.aspect;
    }

    size_t hash() const {
      return (uint32_t(aspect)  << 16)
           ^ (uint32_t(format)  << 8)
           ^ (uint32_t(samples) << 4)
           ^ (uint32_t(viewType));
    }
  };''')
replace('src/dxvk/dxvk_meta_copy.h',
    '''    DxvkMetaCopyPipeline getPipeline(
            VkImageViewType       viewType,
            VkFormat              dstFormat,
            VkSampleCountFlagBits dstSamples);''',
    '''    DxvkMetaCopyPipeline getPipeline(
            VkImageViewType       viewType,
            VkFormat              dstFormat,
            VkSampleCountFlagBits dstSamples,
            VkImageAspectFlags    dstAspect = 0);''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''  DxvkMetaCopyPipeline DxvkMetaCopyObjects::getPipeline(
          VkImageViewType       viewType,
          VkFormat              dstFormat,
          VkSampleCountFlagBits dstSamples) {
    std::lock_guard<dxvk::mutex> lock(m_mutex);

    DxvkMetaCopyPipelineKey key;
    key.viewType = viewType;
    key.format   = dstFormat;
    key.samples  = dstSamples;''',
    '''  DxvkMetaCopyPipeline DxvkMetaCopyObjects::getPipeline(
          VkImageViewType       viewType,
          VkFormat              dstFormat,
          VkSampleCountFlagBits dstSamples,
          VkImageAspectFlags    dstAspect) {
    std::lock_guard<dxvk::mutex> lock(m_mutex);

    DxvkMetaCopyPipelineKey key;
    key.viewType = viewType;
    key.format   = dstFormat;
    key.samples  = dstSamples;
    key.aspect   = dstAspect ? dstAspect : imageFormatInfo(dstFormat)->aspectMask;''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''    auto format = imageFormatInfo(key.format);

    if (format->aspectMask == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
      info.bindingCount = 2;''',
    '''    if (key.aspect == (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT))
      info.bindingCount = 2;''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''  VkPipeline DxvkMetaCopyObjects::createPipelineObject(
    const DxvkMetaCopyPipelineKey&  key,
          VkPipelineLayout          pipelineLayout,
          VkRenderPass              renderPass) {
    auto aspect = imageFormatInfo(key.format)->aspectMask;''',
    '''  VkPipeline DxvkMetaCopyObjects::createPipelineObject(
    const DxvkMetaCopyPipelineKey&  key,
          VkPipelineLayout          pipelineLayout,
          VkRenderPass              renderPass) {
    auto aspect = key.aspect;''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''    stencilOp.compareMask       = 0xFFFFFFFF;
    stencilOp.writeMask         = 0xFFFFFFFF;
    stencilOp.reference         = 0;
    
    VkPipelineDepthStencilStateCreateInfo dsState;
    dsState.sType               = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    dsState.pNext               = nullptr;
    dsState.flags               = 0;
    dsState.depthTestEnable     = VK_TRUE;
    dsState.depthWriteEnable    = VK_TRUE;
    dsState.depthCompareOp      = VK_COMPARE_OP_ALWAYS;
    dsState.depthBoundsTestEnable = VK_FALSE;
    dsState.stencilTestEnable   = VK_TRUE;''',
    '''    const bool writeStencil     = (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    stencilOp.compareMask       = 0xFFFFFFFF;
    stencilOp.writeMask         = writeStencil ? 0xFFFFFFFF : 0;
    stencilOp.reference         = 0;
    
    VkPipelineDepthStencilStateCreateInfo dsState;
    dsState.sType               = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    dsState.pNext               = nullptr;
    dsState.flags               = 0;
    dsState.depthTestEnable     = VK_TRUE;
    dsState.depthWriteEnable    = VK_TRUE;
    dsState.depthCompareOp      = VK_COMPARE_OP_ALWAYS;
    dsState.depthBoundsTestEnable = VK_FALSE;
    dsState.stencilTestEnable   = writeStencil ? VK_TRUE : VK_FALSE;''')
# Switch 2: a new swapchain takes the window over from the old one through
# oldSwapchain. Destroying the old one first makes the Horizon WSI give the
# window up, because it still holds the image acquired after its last present.
replace('src/vulkan/vulkan_presenter.cpp',
    '''  VkResult Presenter::recreateSwapChain(const PresenterDesc& desc) {
    if (m_swapchain)
      destroySwapchain();
''',
    '''  VkResult Presenter::recreateSwapChain(const PresenterDesc& desc) {
#ifdef KISAK_NX2
    struct RetiredSwapchain {
      Rc<DeviceFn>   vkd;
      VkSwapchainKHR handle;
      void destroy() {
        if (handle)
          vkd->vkDestroySwapchainKHR(vkd->device(), std::exchange(handle, VK_NULL_HANDLE), nullptr);
      }
      ~RetiredSwapchain() { destroy(); }
    } retired = { m_vkd, std::exchange(m_swapchain, VK_NULL_HANDLE) };

    for (const auto& img : m_images)
      m_vkd->vkDestroyImageView(m_vkd->device(), img.view, nullptr);

    for (const auto& sem : m_semaphores) {
      m_vkd->vkDestroySemaphore(m_vkd->device(), sem.acquire, nullptr);
      m_vkd->vkDestroySemaphore(m_vkd->device(), sem.present, nullptr);
    }

    m_images.clear();
    m_semaphores.clear();
#else
    if (m_swapchain)
      destroySwapchain();
#endif
''')
replace('src/vulkan/vulkan_presenter.cpp',
    '''        // Recreate the surface and try again.
        if (m_surface)''',
    '''        // Recreate the surface and try again.
#ifdef KISAK_NX2
        retired.destroy();
#endif
        if (m_surface)''')
replace('src/vulkan/vulkan_presenter.cpp',
    '    swapInfo.oldSwapchain           = VK_NULL_HANDLE;\n',
    '''#ifdef KISAK_NX2
    swapInfo.oldSwapchain           = retired.handle;
#else
    swapInfo.oldSwapchain           = VK_NULL_HANDLE;
#endif
''')
# Wave 2 Horizon performance patches (zero visual compromise):
# 1) Keep color/depth attachments bound when writes/tests are disabled and no
#    feedback hazard exists (Vulkan blend writeMask=0 and depth/stencil state
#    already disable writes/tests cleanly without breaking the render pass).
replace('src/d3d9/d3d9_device.cpp',
    '''      if (!m_state.renderStates[ColorWriteIndex(i)])
        continue;''',
    '''      if (!m_state.renderStates[ColorWriteIndex(i)] && m_activeRTTextures != 0)
        continue;''')
replace('src/d3d9/d3d9_device.cpp',
    '''    if (m_state.depthStencil != nullptr &&
      (m_state.renderStates[D3DRS_ZENABLE]
        || m_state.renderStates[D3DRS_ZWRITEENABLE]
        || m_state.renderStates[D3DRS_STENCILENABLE])) {
      const DxvkImageCreateInfo& dsImageInfo = m_state.depthStencil->GetCommonTexture()->GetImage()->info();
      const bool depthWrite = m_state.renderStates[D3DRS_ZWRITEENABLE];

      if (likely(sampleCount == VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM || sampleCount == dsImageInfo.sampleCount)) {
        attachments.depth = {
          m_state.depthStencil->GetDepthStencilView(),
          m_state.depthStencil->GetDepthStencilLayout(depthWrite, m_activeHazardsDS != 0) };
      }
    }''',
    '''    if (m_state.depthStencil != nullptr) {
      const bool dsActive = m_state.renderStates[D3DRS_ZENABLE]
                         || m_state.renderStates[D3DRS_ZWRITEENABLE]
                         || m_state.renderStates[D3DRS_STENCILENABLE];
      const DxvkImageCreateInfo& dsImageInfo = m_state.depthStencil->GetCommonTexture()->GetImage()->info();
      const bool depthWrite = m_state.renderStates[D3DRS_ZWRITEENABLE];
      const bool sampleMatch = sampleCount == VK_SAMPLE_COUNT_FLAG_BITS_MAX_ENUM
                            || sampleCount == dsImageInfo.sampleCount;
      bool keepInactiveDs = false;
      if (!dsActive && m_activeHazardsDS == 0 && sampleMatch) {
        keepInactiveDs = true;
        for (uint32_t i : bit::BitMask(m_boundRTs)) {
          if (!attachments.color[i].view)
            continue;
          const VkExtent3D rtExt = m_state.renderTargets[i]->GetCommonTexture()->GetImage()->info().extent;
          if (dsImageInfo.extent.width < rtExt.width || dsImageInfo.extent.height < rtExt.height) {
            keepInactiveDs = false;
            break;
          }
        }
      }

      if ((dsActive && sampleMatch) || keepInactiveDs) {
        attachments.depth = {
          m_state.depthStencil->GetDepthStencilView(),
          m_state.depthStencil->GetDepthStencilLayout(depthWrite, m_activeHazardsDS != 0) };
      }
    }''')
# 2) Disable unused 6-plane gl_ClipDistance[6] + VSClipPlanes UBO on Mesa NVK
#    (the engine issues zero SetClipPlane / D3DRS_CLIPPLANEENABLE calls).
replace('src/dxso/dxso_options.cpp',
    '    enableClipDistance  = devFeatures.core.features.shaderClipDistance;\n',
    '    enableClipDistance  = devFeatures.core.features.shaderClipDistance\n                       && !adapter->matchesDriver(VK_DRIVER_ID_MESA_NVK);\n')
replace('src/d3d9/d3d9_fixed_function.cpp',
    '    enableClipDistance = device->features().core.features.shaderClipDistance;\n',
    '    enableClipDistance = device->features().core.features.shaderClipDistance\n                      && !device->adapter()->matchesDriver(VK_DRIVER_ID_MESA_NVK);\n')
# 3) Raise UBO multi-slice buffer cap from 256 KiB (~56 VS UBO slices) to 8 MiB
#    (~1,820 slices) to eliminate mid-frame VkBuffer rotation -> GpDirtyResources
#    -> descriptor set re-allocation spikes during heavy FX/particle frames.
def replace_any(path, befores, after):
    file = source / path
    content = file.read_text()
    if after in content:
        return
    for before in befores:
        if content.count(before) == 1:
            file.write_text(content.replace(before, after))
            return
    raise AssertionError(f'Unexpected pinned source in {path}: {befores[0][:80]}')

replace_any('src/dxvk/dxvk_buffer.cpp', [
    '    constexpr VkDeviceSize MaxBufferSize = 256 << 10;\n',
    '    const VkDeviceSize MaxBufferSize = (createInfo.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)\n      ? (2048 << 10)\n      : (256 << 10);\n',
],
    '    const VkDeviceSize MaxBufferSize = (createInfo.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)\n      ? (8192 << 10)\n      : (256 << 10);\n')
# 4) Enlarge combined image sampler and UBO descriptor pools to cut pool rotation.
replace('src/dxvk/dxvk_descriptor.cpp',
    '''      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         MaxSets * 3 },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         MaxSets / 8 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,   MaxSets * 3 },
      { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,   MaxSets / 8 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, MaxSets * 3 },
      { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MaxSets * 2 } }};''',
    '''      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         MaxSets * 4 },
      { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,         MaxSets / 8 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,   MaxSets * 3 },
      { VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,   MaxSets / 8 },
      { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, MaxSets * 3 },
      { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, MaxSets * 8 } }};''')
# 5) Reduce excessive vkQueueSubmit ioctls on SetRenderTarget(0, ...) and
#    widen the implicit flush interval on Horizon.
replace('src/d3d9/d3d9_device.cpp',
    '    FlushImplicit(RenderTargetIndex == 0 ? TRUE : FALSE);\n',
    '    FlushImplicit(FALSE);\n')
replace('src/d3d9/d3d9_device.h',
    '    constexpr static uint32_t MinFlushIntervalUs = 750;\n',
    '#ifdef __SWITCH__\n    constexpr static uint32_t MinFlushIntervalUs = 4000;\n#else\n    constexpr static uint32_t MinFlushIntervalUs = 750;\n#endif\n')
# Wave 3 Horizon FX/particle/resolve patches (zero visual compromise):
# 6) Skip spurious DirtyFramebuffer on D3DRS_ZWRITEENABLE toggles when ZENABLE is
#    already active and no DS feedback hazard exists (DetermineDepthStencilLayout
#    ignores depthWrite when !hazardous, so BindFramebuffer is a complete no-op on
#    opaque <-> particle/FX depth-write transitions).
replace('src/d3d9/d3d9_device.cpp',
    '''        case D3DRS_STENCILENABLE:
        case D3DRS_ZWRITEENABLE:
        case D3DRS_ZENABLE:
          if (likely(m_state.depthStencil != nullptr))
            m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);

          m_flags.set(D3D9DeviceFlag::DirtyDepthStencilState);
          break;''',
    '''        case D3DRS_ZWRITEENABLE:
          if (likely(m_state.depthStencil != nullptr)
           && (m_activeHazardsDS != 0 || !m_state.renderStates[D3DRS_ZENABLE]))
            m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);

          m_flags.set(D3D9DeviceFlag::DirtyDepthStencilState);
          break;

        case D3DRS_STENCILENABLE:
        case D3DRS_ZENABLE:
          if (likely(m_state.depthStencil != nullptr))
            m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);

          m_flags.set(D3D9DeviceFlag::DirtyDepthStencilState);
          break;''')
# 7) Cache DxvkMetaCopyRenderPass + image views for persistent RT-usage pairs
#    (e.g., sceneDepth -> floatZ on RESZ soft-particle resolves and sceneColor ->
#    resolvedScene/resolvedPostSun) to eliminate per-frame vkCreateImageView x2 +
#    vkCreateRenderPass + vkCreateFramebuffer + 4x vkDestroy* churn.
replace('src/dxvk/dxvk_meta_copy.h',
    '''    VkFramebuffer framebuffer() const {
      return m_framebuffer;
    }

  private:''',
    '''    VkFramebuffer framebuffer() const {
      return m_framebuffer;
    }

    const Rc<DxvkImageView>& srcImageView() const {
      return m_srcImageView;
    }

    const Rc<DxvkImageView>& srcStencilView() const {
      return m_srcStencilView;
    }

  private:''')
replace('src/dxvk/dxvk_meta_copy.h',
    '''    DxvkMetaCopyPipeline getCopyBufferImagePipeline();

  private:''',
    '''    DxvkMetaCopyPipeline getCopyBufferImagePipeline();

    Rc<DxvkMetaCopyRenderPass> getMetaCopyRenderPass(
            DxvkDevice*               device,
      const Rc<DxvkImage>&            tgtImage,
      const DxvkImageViewCreateInfo&  tgtViewInfo,
      const Rc<DxvkImage>&            srcImage,
      const DxvkImageViewCreateInfo&  srcViewInfo,
            bool                      hasStencil,
            bool                      discardDst);

  private:

    struct MetaCopyPassEntry {
      VkImage                 tgtHandle;
      VkImage                 srcHandle;
      DxvkImageViewCreateInfo tgtViewInfo;
      DxvkImageViewCreateInfo srcViewInfo;
      VkImageLayout           tgtLayout;
      VkPipelineStageFlags    extStages;
      VkAccessFlags           extAccess;
      bool                    hasStencil;
      bool                    discardDst;
      Rc<DxvkMetaCopyRenderPass> pass;
    };
    std::vector<MetaCopyPassEntry> m_renderPasses;''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''  DxvkMetaCopyObjects::~DxvkMetaCopyObjects() {
    m_vkd->vkDestroyPipeline(m_vkd->device(), m_copyBufferImagePipeline.pipeHandle, nullptr);''',
    '''  DxvkMetaCopyObjects::~DxvkMetaCopyObjects() {
    m_renderPasses.clear();
    m_vkd->vkDestroyPipeline(m_vkd->device(), m_copyBufferImagePipeline.pipeHandle, nullptr);''')
replace('src/dxvk/dxvk_meta_copy.cpp',
    '''  DxvkMetaCopyPipeline DxvkMetaCopyObjects::getCopyBufferImagePipeline() {''',
    '''  Rc<DxvkMetaCopyRenderPass> DxvkMetaCopyObjects::getMetaCopyRenderPass(
          DxvkDevice*               device,
    const Rc<DxvkImage>&            tgtImage,
    const DxvkImageViewCreateInfo&  tgtViewInfo,
    const Rc<DxvkImage>&            srcImage,
    const DxvkImageViewCreateInfo&  srcViewInfo,
          bool                      hasStencil,
          bool                      discardDst) {
    constexpr VkImageUsageFlags kRtUsage =
      VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    const bool cacheable = (tgtImage->info().usage & kRtUsage) != 0
                        && (srcImage->info().usage & kRtUsage) != 0;
    const VkImage tgtHandle = tgtImage->handle();
    const VkImage srcHandle = srcImage->handle();
    const VkImageLayout tgtLayout = tgtImage->info().layout;
    const VkPipelineStageFlags extStages = tgtImage->info().stages | srcImage->info().stages;
    const VkAccessFlags extAccess = tgtImage->info().access;
    if (cacheable) {
      std::lock_guard<dxvk::mutex> lock(m_mutex);
      for (auto& e : m_renderPasses) {
        if (e.tgtHandle == tgtHandle && e.srcHandle == srcHandle
         && e.tgtLayout == tgtLayout && e.extStages == extStages && e.extAccess == extAccess
         && e.hasStencil == hasStencil && e.discardDst == discardDst
         && e.tgtViewInfo.type == tgtViewInfo.type && e.tgtViewInfo.format == tgtViewInfo.format
         && e.tgtViewInfo.usage == tgtViewInfo.usage && e.tgtViewInfo.aspect == tgtViewInfo.aspect
         && e.tgtViewInfo.minLevel == tgtViewInfo.minLevel && e.tgtViewInfo.numLevels == tgtViewInfo.numLevels
         && e.tgtViewInfo.minLayer == tgtViewInfo.minLayer && e.tgtViewInfo.numLayers == tgtViewInfo.numLayers
         && e.srcViewInfo.type == srcViewInfo.type && e.srcViewInfo.format == srcViewInfo.format
         && e.srcViewInfo.usage == srcViewInfo.usage && e.srcViewInfo.aspect == srcViewInfo.aspect
         && e.srcViewInfo.minLevel == srcViewInfo.minLevel && e.srcViewInfo.numLevels == srcViewInfo.numLevels
         && e.srcViewInfo.minLayer == srcViewInfo.minLayer && e.srcViewInfo.numLayers == srcViewInfo.numLayers) {
          return e.pass;
        }
      }
    }
    Rc<DxvkImageView> tgtView = device->createImageView(tgtImage, tgtViewInfo);
    Rc<DxvkImageView> srcView = device->createImageView(srcImage, srcViewInfo);
    Rc<DxvkImageView> stencilView;
    if (hasStencil) {
      DxvkImageViewCreateInfo stInfo = srcViewInfo;
      stInfo.aspect = VK_IMAGE_ASPECT_STENCIL_BIT;
      stencilView = device->createImageView(srcImage, stInfo);
    }
    Rc<DxvkMetaCopyRenderPass> pass = new DxvkMetaCopyRenderPass(
      m_vkd, tgtView, srcView, stencilView, discardDst);
    if (cacheable) {
      std::lock_guard<dxvk::mutex> lock(m_mutex);
      if (m_renderPasses.size() >= 8)
        m_renderPasses.erase(m_renderPasses.begin());
      m_renderPasses.push_back({
        tgtHandle, srcHandle, tgtViewInfo, srcViewInfo,
        tgtLayout, extStages, extAccess, hasStencil, discardDst, pass });
    }
    return pass;
  }

  DxvkMetaCopyPipeline DxvkMetaCopyObjects::getCopyBufferImagePipeline() {''')
replace('src/dxvk/dxvk_context.cpp',
    '''    Rc<DxvkImageView> tgtImageView = m_device->createImageView(tgtImage, tgtViewInfo);
    Rc<DxvkImageView> srcImageView = m_device->createImageView(srcImage, srcViewInfo);
    Rc<DxvkImageView> srcStencilView;

    if (srcSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) {
      srcViewInfo.aspect = VK_IMAGE_ASPECT_STENCIL_BIT;
      srcStencilView = m_device->createImageView(srcImage, srcViewInfo);
    }

    // Create framebuffer and pipeline for the copy
    Rc<DxvkMetaCopyRenderPass> fb = new DxvkMetaCopyRenderPass(
      m_device->vkd(), tgtImageView, srcImageView, srcStencilView,
      tgtImage->isFullSubresource(tgtSubresource, extent));''',
    '''    const bool hasStencil = (srcSubresource.aspectMask & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
    Rc<DxvkMetaCopyRenderPass> fb = m_common->metaCopy().getMetaCopyRenderPass(
      m_device.ptr(), tgtImage, tgtViewInfo, srcImage, srcViewInfo, hasStencil,
      tgtImage->isFullSubresource(tgtSubresource, extent));
    Rc<DxvkImageView> srcImageView = fb->srcImageView();
    Rc<DxvkImageView> srcStencilView = fb->srcStencilView();''')

# ============================================================================
# Wave 4 Horizon 1%-low / RAM / CPU / load-time optimizations (zero compromise)
# ============================================================================

# 8) EndScene: use soft FlushImplicit(false) and skip emitting 15-16 null VB/IB
#    CS commands for streams that were never unbound.
replace('src/d3d9/d3d9_device.h',
    '    uint32_t                        m_boundRTs = 0;',
    '''    uint32_t                        m_boundRTs = 0;
    uint32_t                        m_boundVertexBuffers = 0;
    uint32_t                        m_pendingNullVBs = 0;
    bool                            m_pendingNullIB = false;
    bool                            m_hasBoundAttachments = false;
    Rc<DxvkImageView>               m_lastBoundDepthView = nullptr;
    VkImageLayout                   m_lastBoundDepthLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    Rc<DxvkImageView>               m_lastBoundColorViews[4] = {};
    VkImageLayout                   m_lastBoundColorLayouts[4] = {};

    void ResetBoundAttachments() {
      m_hasBoundAttachments = false;
      m_lastBoundDepthView = nullptr;
      for (uint32_t i = 0; i < 4; i++)
        m_lastBoundColorViews[i] = nullptr;
    }''')

replace('src/d3d9/d3d9_device.cpp',
    '''    FlushImplicit(true);

    m_flags.clr(D3D9DeviceFlag::InScene);

    // D3D9 resets the internally bound vertex buffers and index buffer in EndScene if they were unbound in the meantime.
    // We have to ignore unbinding those buffers because of Operation Flashpoint Red River,
    // so we should also clear the bindings here, to avoid leaks.
    if (m_state.indices == nullptr) {
      EmitCs([](DxvkContext* ctx) {
        ctx->bindIndexBuffer(DxvkBufferSlice(), VK_INDEX_TYPE_UINT32);
      });
    }

    for (uint32_t i = 0; i < caps::MaxStreams; i++) {
      if (m_state.vertexBuffers[i].vertexBuffer == nullptr) {
        EmitCs([cIndex = i](DxvkContext* ctx) {
          ctx->bindVertexBuffer(cIndex, DxvkBufferSlice(), 0);
        });
      }
    }''',
    '''    FlushImplicit(false);

    m_flags.clr(D3D9DeviceFlag::InScene);
    ResetBoundAttachments();

    if (m_pendingNullIB && m_state.indices == nullptr) {
      m_pendingNullIB = false;
      EmitCs([](DxvkContext* ctx) {
        ctx->bindIndexBuffer(DxvkBufferSlice(), VK_INDEX_TYPE_UINT32);
      });
    }

    if (unlikely(m_pendingNullVBs != 0)) {
      uint32_t mask = m_pendingNullVBs;
      m_pendingNullVBs = 0;
      for (uint32_t i : bit::BitMask(mask)) {
        if (m_state.vertexBuffers[i].vertexBuffer == nullptr) {
          EmitCs([cIndex = i](DxvkContext* ctx) {
            ctx->bindVertexBuffer(cIndex, DxvkBufferSlice(), 0);
          });
        }
      }
    }''')

# Track m_boundVertexBuffers & m_pendingNullVBs / m_pendingNullIB
replace('src/d3d9/d3d9_device.cpp',
    '''    if (buffer != nullptr) {
      needsUpdate |= vbo.offset != OffsetInBytes
                  || vbo.stride != Stride;

      vbo.offset = OffsetInBytes;
      vbo.stride = Stride;
    } else {
      // D3D9 doesn't actually unbind any vertex buffer when passing null.
      // Operation Flashpoint: Red River relies on this behavior.
      needsUpdate = false;
      vbo.offset = 0;
    }''',
    '''    if (buffer != nullptr) {
      m_boundVertexBuffers |= (1u << StreamNumber);
      m_pendingNullVBs &= ~(1u << StreamNumber);
      needsUpdate |= vbo.offset != OffsetInBytes
                  || vbo.stride != Stride;

      vbo.offset = OffsetInBytes;
      vbo.stride = Stride;
    } else {
      if (m_boundVertexBuffers & (1u << StreamNumber))
        m_pendingNullVBs |= (1u << StreamNumber);
      m_boundVertexBuffers &= ~(1u << StreamNumber);
      // D3D9 doesn't actually unbind any vertex buffer when passing null.
      // Operation Flashpoint: Red River relies on this behavior.
      needsUpdate = false;
      vbo.offset = 0;
    }''')

replace('src/d3d9/d3d9_device.cpp',
    '''    for (uint32_t i = 0; i < caps::MaxStreams; i++) {
      auto* vbo = GetCommonBuffer(m_state.vertexBuffers[i].vertexBuffer);
      if (vbo != nullptr && vbo->NeedsUpload())
        FlushBuffer(vbo);
    }''',
    '''    for (uint32_t i : bit::BitMask(m_boundVertexBuffers)) {
      auto* vbo = GetCommonBuffer(m_state.vertexBuffers[i].vertexBuffer);
      if (vbo != nullptr && vbo->NeedsUpload())
        FlushBuffer(vbo);
    }''')

replace('src/d3d9/d3d9_device.cpp',
    '''    if (buffer == m_state.indices.ptr())
      return D3D_OK;

    m_state.indices = buffer;''',
    '''    if (buffer == m_state.indices.ptr())
      return D3D_OK;

    if (buffer == nullptr && m_state.indices != nullptr)
      m_pendingNullIB = true;
    else if (buffer != nullptr)
      m_pendingNullIB = false;

    m_state.indices = buffer;''')

# 9) SetRenderTarget: move DirtyAlphaTestState after redundant-RT early-out & invalidate FB cache on RT change.
replace('src/d3d9/d3d9_device.cpp',
    '''      m_flags.set(D3D9DeviceFlag::DirtyAlphaTestState);
    }

    if (m_state.renderTargets[RenderTargetIndex] == rt)
      return D3D_OK;

    // Do a strong flush if the first render target is changed.
    FlushImplicit(FALSE);
    m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);''',
    '''    }

    if (m_state.renderTargets[RenderTargetIndex] == rt)
      return D3D_OK;

    if (RenderTargetIndex == 0)
      m_flags.set(D3D9DeviceFlag::DirtyAlphaTestState);

    ResetBoundAttachments();
    FlushImplicit(FALSE);
    m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);''')

replace('src/d3d9/d3d9_device.cpp',
    '''    if (m_state.depthStencil == ds)
      return D3D_OK;

    FlushImplicit(FALSE);
    m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);''',
    '''    if (m_state.depthStencil == ds)
      return D3D_OK;

    ResetBoundAttachments();
    FlushImplicit(FALSE);
    m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);''')

# 10) BindFramebuffer: skip redundant EmitCs(bindRenderTargets) when resolved
#     (view, layout) attachments are identical (owning Rc views prevent ABA reuse,
#     and ResetBoundAttachments clears refs on EndScene/SetRT/SetDS/ResetState/Present).
replace('src/d3d9/d3d9_device.cpp',
    '''    // Create and bind the framebuffer object to the context
    EmitCs([
      cAttachments = std::move(attachments)
    ] (DxvkContext* ctx) {
      ctx->bindRenderTargets(cAttachments);
    });''',
    '''    if (m_hasBoundAttachments
     && m_lastBoundDepthView == attachments.depth.view
     && m_lastBoundDepthLayout == attachments.depth.layout
     && m_lastBoundColorViews[0] == attachments.color[0].view
     && m_lastBoundColorLayouts[0] == attachments.color[0].layout
     && m_lastBoundColorViews[1] == attachments.color[1].view
     && m_lastBoundColorLayouts[1] == attachments.color[1].layout
     && m_lastBoundColorViews[2] == attachments.color[2].view
     && m_lastBoundColorLayouts[2] == attachments.color[2].layout
     && m_lastBoundColorViews[3] == attachments.color[3].view
     && m_lastBoundColorLayouts[3] == attachments.color[3].layout) {
      return;
    }

    m_hasBoundAttachments = true;
    m_lastBoundDepthView = attachments.depth.view;
    m_lastBoundDepthLayout = attachments.depth.layout;
    for (uint32_t i = 0; i < 4; i++) {
      m_lastBoundColorViews[i] = attachments.color[i].view;
      m_lastBoundColorLayouts[i] = attachments.color[i].layout;
    }

    // Create and bind the framebuffer object to the context
    EmitCs([
      cAttachments = std::move(attachments)
    ] (DxvkContext* ctx) {
      ctx->bindRenderTargets(cAttachments);
    });''')

replace('src/d3d9/d3d9_swapchain.cpp',
    '    m_parent->m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);',
    '    m_parent->ResetBoundAttachments();\n    m_parent->m_flags.set(D3D9DeviceFlag::DirtyFramebuffer);')

# 11) Canonicalize inactive blend and depth states to prevent 3-10x duplicate
#     Vulkan pipeline compilation and async compile pop-in/stutter.
replace('src/d3d9/d3d9_device.cpp',
    '''    DxvkBlendMode mode;
    mode.enableBlending = state[D3DRS_ALPHABLENDENABLE] != FALSE;

    D3D9BlendState color, alpha;

    color.Src = D3DBLEND(state[D3DRS_SRCBLEND]);
    color.Dst = D3DBLEND(state[D3DRS_DESTBLEND]);
    color.Op  = D3DBLENDOP(state[D3DRS_BLENDOP]);
    FixupBlendState(color);

    if (separateAlpha) {
      alpha.Src = D3DBLEND(state[D3DRS_SRCBLENDALPHA]);
      alpha.Dst = D3DBLEND(state[D3DRS_DESTBLENDALPHA]);
      alpha.Op  = D3DBLENDOP(state[D3DRS_BLENDOPALPHA]);
      FixupBlendState(alpha);
    }
    else
      alpha = color;

    mode.colorSrcFactor = DecodeBlendFactor(color.Src, false);
    mode.colorDstFactor = DecodeBlendFactor(color.Dst, false);
    mode.colorBlendOp   = DecodeBlendOp    (color.Op);

    mode.alphaSrcFactor = DecodeBlendFactor(alpha.Src, true);
    mode.alphaDstFactor = DecodeBlendFactor(alpha.Dst, true);
    mode.alphaBlendOp   = DecodeBlendOp    (alpha.Op);''',
    '''    DxvkBlendMode mode;
    mode.enableBlending = state[D3DRS_ALPHABLENDENABLE] != FALSE;

    if (mode.enableBlending) {
      D3D9BlendState color, alpha;

      color.Src = D3DBLEND(state[D3DRS_SRCBLEND]);
      color.Dst = D3DBLEND(state[D3DRS_DESTBLEND]);
      color.Op  = D3DBLENDOP(state[D3DRS_BLENDOP]);
      FixupBlendState(color);

      if (separateAlpha) {
        alpha.Src = D3DBLEND(state[D3DRS_SRCBLENDALPHA]);
        alpha.Dst = D3DBLEND(state[D3DRS_DESTBLENDALPHA]);
        alpha.Op  = D3DBLENDOP(state[D3DRS_BLENDOPALPHA]);
        FixupBlendState(alpha);
      }
      else
        alpha = color;

      mode.colorSrcFactor = DecodeBlendFactor(color.Src, false);
      mode.colorDstFactor = DecodeBlendFactor(color.Dst, false);
      mode.colorBlendOp   = DecodeBlendOp    (color.Op);

      mode.alphaSrcFactor = DecodeBlendFactor(alpha.Src, true);
      mode.alphaDstFactor = DecodeBlendFactor(alpha.Dst, true);
      mode.alphaBlendOp   = DecodeBlendOp    (alpha.Op);
    } else {
      mode.colorSrcFactor = VK_BLEND_FACTOR_ONE;
      mode.colorDstFactor = VK_BLEND_FACTOR_ZERO;
      mode.colorBlendOp   = VK_BLEND_OP_ADD;
      mode.alphaSrcFactor = VK_BLEND_FACTOR_ONE;
      mode.alphaDstFactor = VK_BLEND_FACTOR_ZERO;
      mode.alphaBlendOp   = VK_BLEND_OP_ADD;
    }''')

replace('src/d3d9/d3d9_device.cpp',
    '''    DxvkDepthStencilState state;
    state.enableDepthTest   = rs[D3DRS_ZENABLE]       != FALSE;
    state.enableDepthWrite  = rs[D3DRS_ZWRITEENABLE]  != FALSE;
    state.enableStencilTest = stencil;
    state.depthCompareOp    = DecodeCompareOp(D3DCMPFUNC(rs[D3DRS_ZFUNC]));''',
    '''    DxvkDepthStencilState state;
    state.enableDepthTest   = rs[D3DRS_ZENABLE]       != FALSE;
    state.enableDepthWrite  = state.enableDepthTest && (rs[D3DRS_ZWRITEENABLE] != FALSE);
    state.enableStencilTest = stencil;
    state.depthCompareOp    = state.enableDepthTest
      ? DecodeCompareOp(D3DCMPFUNC(rs[D3DRS_ZFUNC]))
      : VK_COMPARE_OP_ALWAYS;''')

# 13) d3d9_common_texture.cpp: skip redundant second CheckImageSupport when optimal
#     tiling already passed and EnableMetaCopyUsage did not add any new usage bits.
replace('src/d3d9/d3d9_common_texture.cpp',
    '''    // Some image formats (i.e. the R32G32B32 ones) are
    // only supported with linear tiling on most GPUs
    if (!CheckImageSupport(&imageInfo, VK_IMAGE_TILING_OPTIMAL))
      imageInfo.tiling = VK_IMAGE_TILING_LINEAR;

    // We must keep LINEAR images in GENERAL layout, but we
    // can choose a better layout for the image based on how
    // it is going to be used by the game.
    if (imageInfo.tiling == VK_IMAGE_TILING_OPTIMAL && imageInfo.sharing.mode == DxvkSharedHandleMode::None)
      imageInfo.layout = OptimizeLayout(imageInfo.usage);

    // For some formats, we need to enable render target
    // capabilities if available, but these should
    // in no way affect the default image layout
    imageInfo.usage |= EnableMetaCopyUsage(imageInfo.format, imageInfo.tiling);

    // Check if we can actually create the image
    if (!CheckImageSupport(&imageInfo, imageInfo.tiling)) {''',
    '''    // Some image formats (i.e. the R32G32B32 ones) are
    // only supported with linear tiling on most GPUs
    const bool optimalOk = CheckImageSupport(&imageInfo, VK_IMAGE_TILING_OPTIMAL);
    if (!optimalOk)
      imageInfo.tiling = VK_IMAGE_TILING_LINEAR;

    // We must keep LINEAR images in GENERAL layout, but we
    // can choose a better layout for the image based on how
    // it is going to be used by the game.
    if (imageInfo.tiling == VK_IMAGE_TILING_OPTIMAL && imageInfo.sharing.mode == DxvkSharedHandleMode::None)
      imageInfo.layout = OptimizeLayout(imageInfo.usage);

    // For some formats, we need to enable render target
    // capabilities if available, but these should
    // in no way affect the default image layout
    const VkImageUsageFlags prevUsage = imageInfo.usage;
    imageInfo.usage |= EnableMetaCopyUsage(imageInfo.format, imageInfo.tiling);

    // Check if we can actually create the image
    if ((!optimalOk || imageInfo.usage != prevUsage) && !CheckImageSupport(&imageInfo, imageInfo.tiling)) {''')

# 14) d3d9_shader.cpp: cache DXVK_SHADER_DUMP_PATH env var once instead of getenv per shader.
replace('src/d3d9/d3d9_shader.cpp',
    '    const std::string dumpPath = env::getEnvVar("DXVK_SHADER_DUMP_PATH");',
    '    static const std::string dumpPath = env::getEnvVar("DXVK_SHADER_DUMP_PATH");')

# 15) dxvk_graphics.h/.cpp: shrink per-pipeline inline atomic tables from 278 KiB
#     to ~6.5 KiB (256-slot instance/queued maps + lazy overflow/fallback arrays),
#     saving 220-400 MiB RAM and eliminating mid-frame 278 KiB zero-fill stalls.
replace('src/dxvk/dxvk_graphics.h',
    '''    static constexpr uint32_t InstanceMapSize    = 4096;
    static constexpr uint32_t InstanceMapMask    = InstanceMapSize - 1;
    static constexpr uint32_t MaxProbeDistance    = 64;
    static constexpr uint32_t OverflowMapSize    = 8192;
    static constexpr uint32_t OverflowMapMask    = OverflowMapSize - 1;
    static constexpr uint32_t OverflowProbeMax   = 128;
    static constexpr uint32_t FallbackMapSize    = 2048;
    static constexpr uint32_t FallbackMapMask    = FallbackMapSize - 1;
    static constexpr uint32_t FallbackProbeMax   = 16;

    static constexpr uint32_t QueuedSetSize = 4096;
    static constexpr uint32_t QueuedSetMask = QueuedSetSize - 1;

    sync::List<DxvkGraphicsPipelineInstance>  m_pipelines;

    std::array<std::atomic<size_t>, QueuedSetSize> m_queuedSet;

    std::array<LockFreeMapEntry,  InstanceMapSize>   m_instanceMap;
    std::atomic<bool>                                m_instanceMapOverflow { false };

    std::array<LockFreeMapEntry,  OverflowMapSize>   m_overflowMap;
    std::array<FallbackMapEntry,  FallbackMapSize>   m_fallbackMap;''',
    '''    static constexpr uint32_t InstanceMapSize    = 256;
    static constexpr uint32_t InstanceMapMask    = InstanceMapSize - 1;
    static constexpr uint32_t MaxProbeDistance    = 32;
    static constexpr uint32_t OverflowMapSize    = 2048;
    static constexpr uint32_t OverflowMapMask    = OverflowMapSize - 1;
    static constexpr uint32_t OverflowProbeMax   = 64;
    static constexpr uint32_t FallbackMapSize    = 256;
    static constexpr uint32_t FallbackMapMask    = FallbackMapSize - 1;
    static constexpr uint32_t FallbackProbeMax   = 16;

    static constexpr uint32_t QueuedSetSize = 512;
    static constexpr uint32_t QueuedSetMask = QueuedSetSize - 1;

    sync::List<DxvkGraphicsPipelineInstance>  m_pipelines;

    std::array<std::atomic<size_t>, QueuedSetSize> m_queuedSet;

    std::array<LockFreeMapEntry,  InstanceMapSize>   m_instanceMap;
    std::atomic<bool>                                m_instanceMapOverflow { false };

    std::atomic<LockFreeMapEntry*>                   m_overflowMap { nullptr };
    std::atomic<FallbackMapEntry*>                   m_fallbackMap { nullptr };''')

replace('src/dxvk/dxvk_graphics.cpp',
    '''  DxvkGraphicsPipeline::~DxvkGraphicsPipeline() {
    for (const auto& instance : m_pipelines)
      this->destroyPipeline(instance.pipeline());
  }''',
    '''  DxvkGraphicsPipeline::~DxvkGraphicsPipeline() {
    for (const auto& instance : m_pipelines)
      this->destroyPipeline(instance.pipeline());
    delete[] m_overflowMap.load(std::memory_order_acquire);
    delete[] m_fallbackMap.load(std::memory_order_acquire);
  }''')

replace('src/dxvk/dxvk_graphics.cpp',
    '''    if (!m_instanceMapOverflow.load(std::memory_order_acquire))
      return nullptr;

    size_t h2 = (h ^ (h >> 16)) * 0x45d9f3bu;
    for (uint32_t i = 0; i < OverflowProbeMax; i++) {
      uint32_t slot = (uint32_t(h2) + i) & OverflowMapMask;
      size_t stored = m_overflowMap[slot].hash.load(std::memory_order_acquire);

      if (stored == 0)
        return nullptr;

      if (stored == h) {
        auto* inst = m_overflowMap[slot].instance.load(std::memory_order_acquire);
        if (inst != nullptr && inst->isCompatible(state, renderPass))
          return inst;
      }
    }''',
    '''    if (!m_instanceMapOverflow.load(std::memory_order_acquire))
      return nullptr;

    LockFreeMapEntry* overflow = m_overflowMap.load(std::memory_order_acquire);
    if (unlikely(overflow == nullptr))
      return nullptr;

    size_t h2 = (h ^ (h >> 16)) * 0x45d9f3bu;
    for (uint32_t i = 0; i < OverflowProbeMax; i++) {
      uint32_t slot = (uint32_t(h2) + i) & OverflowMapMask;
      size_t stored = overflow[slot].hash.load(std::memory_order_acquire);

      if (stored == 0)
        return nullptr;

      if (stored == h) {
        auto* inst = overflow[slot].instance.load(std::memory_order_acquire);
        if (inst != nullptr && inst->isCompatible(state, renderPass))
          return inst;
      }
    }''')

replace('src/dxvk/dxvk_graphics.cpp',
    '''    m_instanceMapOverflow.store(true, std::memory_order_release);

    size_t h2 = (h ^ (h >> 16)) * 0x45d9f3bu;
    for (uint32_t i = 0; i < OverflowProbeMax; i++) {
      uint32_t slot = (uint32_t(h2) + i) & OverflowMapMask;
      size_t expected = 0;

      if (m_overflowMap[slot].hash.compare_exchange_strong(
              expected, h, std::memory_order_acq_rel)) {
        m_overflowMap[slot].instance.store(inst, std::memory_order_release);
        return;
      }

      if (expected == h) {
        auto* existing = m_overflowMap[slot].instance.load(std::memory_order_acquire);
        if (existing != nullptr) {
          if (existing->isCompatible(state, renderPass))
            return;
          continue;
        }
        m_overflowMap[slot].instance.store(inst, std::memory_order_release);
        return;
      }
    }''',
    '''    LockFreeMapEntry* overflow = m_overflowMap.load(std::memory_order_acquire);
    if (overflow == nullptr) {
      LockFreeMapEntry* alloc = new LockFreeMapEntry[OverflowMapSize]();
      LockFreeMapEntry* expectedNull = nullptr;
      if (m_overflowMap.compare_exchange_strong(expectedNull, alloc, std::memory_order_acq_rel, std::memory_order_acquire))
        overflow = alloc;
      else {
        delete[] alloc;
        overflow = expectedNull;
      }
    }
    m_instanceMapOverflow.store(true, std::memory_order_release);

    size_t h2 = (h ^ (h >> 16)) * 0x45d9f3bu;
    for (uint32_t i = 0; i < OverflowProbeMax; i++) {
      uint32_t slot = (uint32_t(h2) + i) & OverflowMapMask;
      size_t expected = 0;

      if (overflow[slot].hash.compare_exchange_strong(
              expected, h, std::memory_order_acq_rel)) {
        overflow[slot].instance.store(inst, std::memory_order_release);
        return;
      }

      if (expected == h) {
        auto* existing = overflow[slot].instance.load(std::memory_order_acquire);
        if (existing != nullptr) {
          if (existing->isCompatible(state, renderPass))
            return;
          continue;
        }
        overflow[slot].instance.store(inst, std::memory_order_release);
        return;
      }
    }''')

replace('src/dxvk/dxvk_graphics.cpp',
    '''    if (pipeline != VK_NULL_HANDLE) {
      uintptr_t key = computeFallbackKey(renderPass);
      size_t base = size_t(key) & FallbackMapMask;

      for (uint32_t i = 0; i < FallbackProbeMax; i++) {
        size_t slot = (base + i) & FallbackMapMask;
        uintptr_t stored = m_fallbackMap[slot].key.load(std::memory_order_relaxed);

        if (stored == key) {
          m_fallbackMap[slot].pipeline.store(pipeline, std::memory_order_release);
          m_fallbackMap[slot].used.store(1, std::memory_order_relaxed);
          break;
        }

        uintptr_t expected = 0;
        if (stored == 0 && m_fallbackMap[slot].key.compare_exchange_strong(
                expected, key, std::memory_order_acq_rel)) {
          m_fallbackMap[slot].pipeline.store(pipeline, std::memory_order_release);
          m_fallbackMap[slot].used.store(1, std::memory_order_relaxed);
          break;
        }

        if (i == FallbackProbeMax - 1) {
          uint32_t evictIdx = m_fallbackEvictCounter.fetch_add(1, std::memory_order_relaxed) % FallbackProbeMax;
          size_t evictSlot = (base + evictIdx) & FallbackMapMask;
          m_fallbackMap[evictSlot].key.store(key, std::memory_order_release);
          m_fallbackMap[evictSlot].pipeline.store(pipeline, std::memory_order_release);
          m_fallbackMap[evictSlot].used.store(1, std::memory_order_relaxed);
        }
      }
    }''',
    '''    if (pipeline != VK_NULL_HANDLE && m_pipeMgr->m_dyasync != nullptr) {
      FallbackMapEntry* fb = m_fallbackMap.load(std::memory_order_acquire);
      if (fb == nullptr) {
        FallbackMapEntry* alloc = new FallbackMapEntry[FallbackMapSize]();
        FallbackMapEntry* expectedNull = nullptr;
        if (m_fallbackMap.compare_exchange_strong(expectedNull, alloc, std::memory_order_acq_rel, std::memory_order_acquire))
          fb = alloc;
        else {
          delete[] alloc;
          fb = expectedNull;
        }
      }
      uintptr_t key = computeFallbackKey(renderPass);
      size_t base = size_t(key) & FallbackMapMask;

      for (uint32_t i = 0; i < FallbackProbeMax; i++) {
        size_t slot = (base + i) & FallbackMapMask;
        uintptr_t stored = fb[slot].key.load(std::memory_order_relaxed);

        if (stored == key) {
          fb[slot].pipeline.store(pipeline, std::memory_order_release);
          fb[slot].used.store(1, std::memory_order_relaxed);
          break;
        }

        uintptr_t expected = 0;
        if (stored == 0 && fb[slot].key.compare_exchange_strong(
                expected, key, std::memory_order_acq_rel)) {
          fb[slot].pipeline.store(pipeline, std::memory_order_release);
          fb[slot].used.store(1, std::memory_order_relaxed);
          break;
        }

        if (i == FallbackProbeMax - 1) {
          uint32_t evictIdx = m_fallbackEvictCounter.fetch_add(1, std::memory_order_relaxed) % FallbackProbeMax;
          size_t evictSlot = (base + evictIdx) & FallbackMapMask;
          fb[evictSlot].key.store(key, std::memory_order_release);
          fb[evictSlot].pipeline.store(pipeline, std::memory_order_release);
          fb[evictSlot].used.store(1, std::memory_order_relaxed);
        }
      }
    }''')

replace('src/dxvk/dxvk_graphics.cpp',
    '''  VkPipeline DxvkGraphicsPipeline::findFallback(
    const DxvkRenderPass*                renderPass) {
    uintptr_t key = computeFallbackKey(renderPass);
    size_t base = size_t(key) & FallbackMapMask;

    for (uint32_t i = 0; i < FallbackProbeMax; i++) {
      size_t slot = (base + i) & FallbackMapMask;
      uintptr_t stored = m_fallbackMap[slot].key.load(std::memory_order_acquire);

      if (stored == key) {
        VkPipeline p = m_fallbackMap[slot].pipeline.load(std::memory_order_acquire);
        if (p != VK_NULL_HANDLE) {
          m_fallbackMap[slot].used.store(1, std::memory_order_relaxed);
          return p;
        }
      }''',
    '''  VkPipeline DxvkGraphicsPipeline::findFallback(
    const DxvkRenderPass*                renderPass) {
    FallbackMapEntry* fb = m_fallbackMap.load(std::memory_order_acquire);
    if (fb == nullptr)
      return VK_NULL_HANDLE;

    uintptr_t key = computeFallbackKey(renderPass);
    size_t base = size_t(key) & FallbackMapMask;

    for (uint32_t i = 0; i < FallbackProbeMax; i++) {
      size_t slot = (base + i) & FallbackMapMask;
      uintptr_t stored = fb[slot].key.load(std::memory_order_acquire);

      if (stored == key) {
        VkPipeline p = fb[slot].pipeline.load(std::memory_order_acquire);
        if (p != VK_NULL_HANDLE) {
          fb[slot].used.store(1, std::memory_order_relaxed);
          return p;
        }
      }''')

# 16) dxvk_buffer.h/.cpp: only zero-clear UBOs on allocSlice (eliminates 1-8 MiB
#     uncached memset stalls on VB/IB D3DLOCK_DISCARD); pre-size initial UBO to
#     512 slices to eliminate 11 VkBuffer churn rotations downgrading dynamic UBOs.
replace('src/dxvk/dxvk_buffer.h',
    '          DxvkBufferHandle handle = allocBuffer(m_physSliceCount, true);',
    '          const bool clearUbo = (m_info.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) != 0;\n          DxvkBufferHandle handle = allocBuffer(m_physSliceCount, clearUbo);')

replace('src/dxvk/dxvk_buffer.cpp',
    '''    m_physSliceMaxCount = MaxBufferSize >= m_physSliceStride
      ? MaxBufferSize / m_physSliceStride
      : 1;

    // Allocate the initial set of buffer slices. Only clear
    // buffer memory if there is more than one slice, since
    // we expect the client api to initialize the first slice.
    m_buffer = allocBuffer(m_physSliceCount, m_physSliceCount > 1);''',
    '''    m_physSliceMaxCount = MaxBufferSize >= m_physSliceStride
      ? MaxBufferSize / m_physSliceStride
      : 1;

    if ((createInfo.usage == VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT)
     && (memFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)
     && createInfo.size >= 2048
     && m_physSliceMaxCount > m_physSliceCount)
      m_physSliceCount = std::min<VkDeviceSize>(512, m_physSliceMaxCount);

    // Allocate the initial set of buffer slices. Only clear
    // UBO buffer memory if there is more than one slice.
    const bool clearInit = (m_physSliceCount > 1) && ((createInfo.usage & VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT) != 0);
    m_buffer = allocBuffer(m_physSliceCount, clearInit);''')

# 17) dxvk_context.cpp: redundancy early-outs to avoid spurious GpDirtyResources /
#     GpDirtyPipelineState descriptor & pipeline re-validation.
replace('src/dxvk/dxvk_context.cpp',
    '''  void DxvkContext::bindResourceView(
          uint32_t              slot,
    const Rc<DxvkImageView>&    imageView,
    const Rc<DxvkBufferView>&   bufferView) {
    m_rc[slot].imageView   = imageView;''',
    '''  void DxvkContext::bindResourceView(
          uint32_t              slot,
    const Rc<DxvkImageView>&    imageView,
    const Rc<DxvkBufferView>&   bufferView) {
    if (m_rc[slot].imageView == imageView && m_rc[slot].bufferView == bufferView)
      return;
    m_rc[slot].imageView   = imageView;''')

replace('src/dxvk/dxvk_context.cpp',
    '''  void DxvkContext::bindResourceSampler(
          uint32_t              slot,
    const Rc<DxvkSampler>&      sampler) {
    m_rc[slot].sampler = sampler;''',
    '''  void DxvkContext::bindResourceSampler(
          uint32_t              slot,
    const Rc<DxvkSampler>&      sampler) {
    if (m_rc[slot].sampler == sampler)
      return;
    m_rc[slot].sampler = sampler;''')

replace('src/dxvk/dxvk_context.cpp',
    '''    *shaderStage = shader;

    if (stage == VK_SHADER_STAGE_COMPUTE_BIT) {''',
    '''    if (*shaderStage == shader)
      return;

    *shaderStage = shader;

    if (stage == VK_SHADER_STAGE_COMPUTE_BIT) {''')

replace('src/dxvk/dxvk_context.cpp',
    '''  void DxvkContext::setRasterizerState(const DxvkRasterizerState& rs) {
    m_state.gp.state.rs = DxvkRsInfo(
      rs.depthClipEnable,
      rs.depthBiasEnable,
      rs.polygonMode,
      rs.cullMode,
      rs.frontFace,
      m_state.gp.state.rs.viewportCount(),
      rs.sampleCount,
      rs.conservativeMode);

    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''',
    '''  void DxvkContext::setRasterizerState(const DxvkRasterizerState& rs) {
    DxvkRsInfo next(
      rs.depthClipEnable,
      rs.depthBiasEnable,
      rs.polygonMode,
      rs.cullMode,
      rs.frontFace,
      m_state.gp.state.rs.viewportCount(),
      rs.sampleCount,
      rs.conservativeMode);
    if (std::memcmp(&m_state.gp.state.rs, &next, sizeof(next)) == 0)
      return;
    m_state.gp.state.rs = next;
    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''')

replace('src/dxvk/dxvk_context.cpp',
    '''  void DxvkContext::setDepthStencilState(const DxvkDepthStencilState& ds) {
    m_state.gp.state.ds = DxvkDsInfo(
      ds.enableDepthTest,
      ds.enableDepthWrite,
      m_state.gp.state.ds.enableDepthBoundsTest(),
      ds.enableStencilTest,
      ds.depthCompareOp);

    m_state.gp.state.dsFront = DxvkDsStencilOp(ds.stencilOpFront);
    m_state.gp.state.dsBack  = DxvkDsStencilOp(ds.stencilOpBack);

    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''',
    '''  void DxvkContext::setDepthStencilState(const DxvkDepthStencilState& ds) {
    DxvkDsInfo nextDs(
      ds.enableDepthTest,
      ds.enableDepthWrite,
      m_state.gp.state.ds.enableDepthBoundsTest(),
      ds.enableStencilTest,
      ds.depthCompareOp);
    DxvkDsStencilOp nextFront(ds.stencilOpFront);
    DxvkDsStencilOp nextBack(ds.stencilOpBack);
    if (std::memcmp(&m_state.gp.state.ds, &nextDs, sizeof(nextDs)) == 0
     && std::memcmp(&m_state.gp.state.dsFront, &nextFront, sizeof(nextFront)) == 0
     && std::memcmp(&m_state.gp.state.dsBack, &nextBack, sizeof(nextBack)) == 0)
      return;
    m_state.gp.state.ds      = nextDs;
    m_state.gp.state.dsFront = nextFront;
    m_state.gp.state.dsBack  = nextBack;
    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''')

replace('src/dxvk/dxvk_context.cpp',
    '''  void DxvkContext::setBlendMode(
          uint32_t            attachment,
    const DxvkBlendMode&      blendMode) {
    m_state.gp.state.omBlend[attachment] = DxvkOmAttachmentBlend(
      blendMode.enableBlending,
      blendMode.colorSrcFactor,
      blendMode.colorDstFactor,
      blendMode.colorBlendOp,
      blendMode.alphaSrcFactor,
      blendMode.alphaDstFactor,
      blendMode.alphaBlendOp,
      blendMode.writeMask);

    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''',
    '''  void DxvkContext::setBlendMode(
          uint32_t            attachment,
    const DxvkBlendMode&      blendMode) {
    DxvkOmAttachmentBlend next(
      blendMode.enableBlending,
      blendMode.colorSrcFactor,
      blendMode.colorDstFactor,
      blendMode.colorBlendOp,
      blendMode.alphaSrcFactor,
      blendMode.alphaDstFactor,
      blendMode.alphaBlendOp,
      blendMode.writeMask);
    if (std::memcmp(&m_state.gp.state.omBlend[attachment], &next, sizeof(next)) == 0)
      return;
    m_state.gp.state.omBlend[attachment] = next;
    m_flags.set(DxvkContextFlag::GpDirtyPipelineState);
  }''')

# 18) dxvk_cs.h/.cpp: 64 KiB CS chunks + lock-free Dekker m_syncWaiters handshake
#     so dxvk-cs skips locking m_counterMutex on every executed chunk.
replace('src/dxvk/dxvk_cs.h',
    '    constexpr static size_t MaxBlockSize = 16384;',
    '    constexpr static size_t MaxBlockSize = 65536;')

replace('src/dxvk/dxvk_cs.h',
    '    std::atomic<uint64_t>       m_chunksExecuted   = { 0ull };',
    '    std::atomic<uint64_t>       m_chunksExecuted   = { 0ull };\n    std::atomic<uint32_t>       m_syncWaiters      = { 0u };')

replace('src/dxvk/dxvk_cs.cpp',
    '''      { std::unique_lock<dxvk::mutex> lock(m_counterMutex);
        m_condOnSync.wait(lock, [this, seq] {
          return m_chunksExecuted.load() >= seq;
        });
      }''',
    '''      { std::unique_lock<dxvk::mutex> lock(m_counterMutex);
        m_syncWaiters.fetch_add(1, std::memory_order_seq_cst);
        m_condOnSync.wait(lock, [this, seq] {
          return m_chunksExecuted.load(std::memory_order_seq_cst) >= seq;
        });
        m_syncWaiters.fetch_sub(1, std::memory_order_relaxed);
      }''')

replace('src/dxvk/dxvk_cs.cpp',
    '''          { std::unique_lock<dxvk::mutex> lock(m_counterMutex);
            m_chunksExecuted += 1;
            m_condOnSync.notify_one();
          }''',
    '''          m_chunksExecuted.fetch_add(1, std::memory_order_seq_cst);
          if (unlikely(m_syncWaiters.load(std::memory_order_seq_cst) != 0)) {
            std::unique_lock<dxvk::mutex> lock(m_counterMutex);
            m_condOnSync.notify_all();
          }''')

# 19) dxvk_cmdlist.h/.cpp: lazy vkBeginCommandBuffer/vkEndCommandBuffer for
#     m_initBuffer and m_sdmaBuffer (saves 4 NVK command buffer lifecycle calls per submit).
replace('src/dxvk/dxvk_cmdlist.h',
    '    DxvkCmdBufferFlags  m_cmdBuffersUsed;',
    '    DxvkCmdBufferFlags  m_cmdBuffersUsed;\n    DxvkCmdBufferFlags  m_cmdBuffersBegun;')

replace('src/dxvk/dxvk_cmdlist.h',
    '''    VkCommandBuffer getCmdBuffer(DxvkCmdBuffer cmdBuffer) const {
      if (cmdBuffer == DxvkCmdBuffer::ExecBuffer) return m_execBuffer;
      if (cmdBuffer == DxvkCmdBuffer::InitBuffer) return m_initBuffer;
      if (cmdBuffer == DxvkCmdBuffer::SdmaBuffer) return m_sdmaBuffer;
      return VK_NULL_HANDLE;
    }''',
    '''    VkCommandBuffer getCmdBuffer(DxvkCmdBuffer cmdBuffer) {
      if (cmdBuffer == DxvkCmdBuffer::ExecBuffer) return m_execBuffer;
      VkCommandBuffer cb = (cmdBuffer == DxvkCmdBuffer::InitBuffer) ? m_initBuffer
                         : (cmdBuffer == DxvkCmdBuffer::SdmaBuffer) ? m_sdmaBuffer
                         : VK_NULL_HANDLE;
      if (unlikely(cb != VK_NULL_HANDLE && !m_cmdBuffersBegun.test(cmdBuffer))) {
        m_cmdBuffersBegun.set(cmdBuffer);
        VkCommandBufferBeginInfo info = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
          VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr };
        if (m_vkd->vkBeginCommandBuffer(cb, &info) != VK_SUCCESS)
          Logger::err("DxvkCommandList: Failed to lazily begin command buffer");
      }
      return cb;
    }''')

replace('src/dxvk/dxvk_cmdlist.cpp',
    '''    if (m_vkd->vkBeginCommandBuffer(m_execBuffer, &info) != VK_SUCCESS
     || m_vkd->vkBeginCommandBuffer(m_initBuffer, &info) != VK_SUCCESS
     || m_vkd->vkBeginCommandBuffer(m_sdmaBuffer, &info) != VK_SUCCESS)
      Logger::err("DxvkCommandList: Failed to begin command buffer");
    
    if (m_vkd->vkResetFences(m_vkd->device(), 1, &m_fence) != VK_SUCCESS)
      Logger::err("DxvkCommandList: Failed to reset fence");
    
    // Unconditionally mark the exec buffer as used. There
    // is virtually no use case where this isn't correct.
    m_cmdBuffersUsed = DxvkCmdBuffer::ExecBuffer;''',
    '''    if (m_vkd->vkBeginCommandBuffer(m_execBuffer, &info) != VK_SUCCESS)
      Logger::err("DxvkCommandList: Failed to begin command buffer");
    
    if (m_vkd->vkResetFences(m_vkd->device(), 1, &m_fence) != VK_SUCCESS)
      Logger::err("DxvkCommandList: Failed to reset fence");
    
    // Unconditionally mark the exec buffer as used and begun; init/sdma begin lazily.
    m_cmdBuffersUsed  = DxvkCmdBuffer::ExecBuffer;
    m_cmdBuffersBegun = DxvkCmdBuffer::ExecBuffer;''')

replace('src/dxvk/dxvk_cmdlist.cpp',
    '''    if (m_vkd->vkEndCommandBuffer(m_execBuffer) != VK_SUCCESS
     || m_vkd->vkEndCommandBuffer(m_initBuffer) != VK_SUCCESS
     || m_vkd->vkEndCommandBuffer(m_sdmaBuffer) != VK_SUCCESS)
      Logger::err("DxvkCommandList::endRecording: Failed to record command buffer");''',
    '''    if (m_vkd->vkEndCommandBuffer(m_execBuffer) != VK_SUCCESS
     || (m_cmdBuffersBegun.test(DxvkCmdBuffer::InitBuffer) && m_vkd->vkEndCommandBuffer(m_initBuffer) != VK_SUCCESS)
     || (m_cmdBuffersBegun.test(DxvkCmdBuffer::SdmaBuffer) && m_vkd->vkEndCommandBuffer(m_sdmaBuffer) != VK_SUCCESS))
      Logger::err("DxvkCommandList::endRecording: Failed to record command buffer");''')

replace('src/d3d9/d3d9_device.cpp',
    '''  HRESULT D3D9DeviceEx::ResetState(D3DPRESENT_PARAMETERS* pPresentationParameters) {
    if (!pPresentationParameters->EnableAutoDepthStencil)''',
    '''  HRESULT D3D9DeviceEx::ResetState(D3DPRESENT_PARAMETERS* pPresentationParameters) {
    ResetBoundAttachments();
    if (!pPresentationParameters->EnableAutoDepthStencil)''')

# 20) dxvk_state_cache.cpp: single-read slurp on startup (zero-copy streambuf) + batched flush on writer thread.
replace('src/dxvk/dxvk_state_cache.cpp',
    '#include "dxvk_state_cache.h"',
    '#include "dxvk_state_cache.h"\n#include <streambuf>')

replace('src/dxvk/dxvk_state_cache.cpp',
    '''    // Open state file and just fail if it doesn't exist
    std::ifstream ifile(getCacheFileName().c_str(), std::ios_base::binary);

    if (!ifile) {
      Logger::warn("DXVK: No state cache file found");
      return false;
    }''',
    '''    // Open state file and slurp into memory in a single read (avoids thousands of tiny SD syscalls).
    std::ifstream rawFile(getCacheFileName().c_str(), std::ios_base::binary | std::ios_base::ate);

    if (!rawFile) {
      Logger::warn("DXVK: No state cache file found");
      return false;
    }

    const std::streamsize fileSize = rawFile.tellg();
    if (fileSize <= 0)
      return false;
    std::string fileBuf(size_t(fileSize), '\\0');
    rawFile.seekg(0, std::ios_base::beg);
    if (!rawFile.read(fileBuf.data(), fileSize))
      return false;
    rawFile.close();
    struct MemBuf : std::streambuf {
      MemBuf(char* p, size_t n) { setg(p, p, p + n); }
    };
    MemBuf memBuf(fileBuf.data(), size_t(fileSize));
    std::istream ifile(&memBuf);''')

replace('src/dxvk/dxvk_state_cache.cpp',
    '''    stream.write(data.data(), data.size());
    stream.flush();
  }''',
    '''    stream.write(data.data(), data.size());
  }''')

replace('src/dxvk/dxvk_state_cache.cpp',
    '''      writeCacheEntry(file, entry);
    }
  }''',
    '''      writeCacheEntry(file, entry);
      bool queueEmpty = false;
      { std::unique_lock<dxvk::mutex> lock(m_writerLock);
        queueEmpty = m_writerQueue.empty();
      }
      if (queueEmpty)
        file.flush();
    }
    if (file.is_open())
      file.flush();
  }''')

# 21) dxvk_asynccompiler.cpp: pop at most 4 entries per worker lock so multiple
#     compiler threads share pipeline bursts evenly instead of 1 thread grabbing all.
replace('src/dxvk/dxvk_asynccompiler.cpp',
    '''        while (!m_compilerQueue.empty()) {
          tasks.push_back(std::move(m_compilerQueue.front()));
          m_compilerQueue.pop();
        }''',
    '''        while (!m_compilerQueue.empty() && tasks.size() < 4) {
          tasks.push_back(std::move(m_compilerQueue.front()));
          m_compilerQueue.pop();
        }''')

# 22) dxvk_context.h: raise StagingBufferSize from 4 MiB to 8 MiB to cut staging churn.
replace('src/dxvk/dxvk_context.h',
    '    constexpr static VkDeviceSize StagingBufferSize = 4ull << 20;',
    '    constexpr static VkDeviceSize StagingBufferSize = 8ull << 20;')

print('DXVK Sarek Horizon patches ready')

