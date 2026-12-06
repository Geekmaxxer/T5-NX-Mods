"""Idempotent Horizon changes for Sarek 1.14.1 (0c0e8f6f62c7cb37dbf5d38413517efa00c08fef)."""
from pathlib import Path
import sys
source=Path(sys.argv[1])
assert "version : 'v1.14.1'" in (source/'meson.build').read_text()
def replace(path,before,after):
    file=source/path
    content=file.read_text()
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
print('DXVK Sarek Horizon patches ready')
