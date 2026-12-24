/*
 * GW3DVK.C - the Vulkan scene of the 3D test: a swapchain, a depth buffer,
 * a texture through a staging buffer, a pipeline with SPIR-V shaders
 * (GW3D.VERT, GW3D.FRAG), two pictures in flight. Vulkan 1.0 is enough.
 *
 * By ages2001, part of GPUWIN and WINVBE (Retro-Driver-Consortium).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "GW3D.H"
#include "GW3DSPV.H"

#define INST(X) X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceFormatProperties) X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkCreateWin32SurfaceKHR) \
    X(vkDestroySurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define DEV(X) X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateSwapchainKHR) \
    X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) \
    X(vkQueueSubmit) X(vkCreateImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) X(vkCreateImageView) \
    X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkAllocateMemory) X(vkMapMemory) \
    X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkCreateShaderModule) X(vkCreatePipelineLayout) \
    X(vkCreateGraphicsPipelines) X(vkCreateCommandPool) X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdPushConstants) \
    X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDrawIndexed) X(vkCmdBindDescriptorSets) \
    X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCreateSemaphore) X(vkCreateFence) X(vkWaitForFences) \
    X(vkResetFences) X(vkResetCommandBuffer) X(vkCreateSampler) X(vkCreateDescriptorSetLayout) X(vkCreateDescriptorPool) \
    X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkFreeMemory) X(vkDestroyBuffer) X(vkDestroyImage) \
    X(vkDestroyImageView) X(vkDestroyRenderPass) X(vkDestroyFramebuffer) X(vkDestroyShaderModule) \
    X(vkDestroyPipelineLayout) X(vkDestroyPipeline) X(vkDestroyCommandPool) X(vkDestroySemaphore) X(vkDestroyFence) \
    X(vkDestroySampler) X(vkDestroyDescriptorSetLayout) X(vkDestroyDescriptorPool)
#define FN(n) static PFN_##n p_##n;
INST(FN)
DEV(FN)
#undef FN

#define NIMG 8
static HMODULE lib;
static PFN_vkGetInstanceProcAddr gipa;
static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue queue;
static VkSurfaceKHR surf;
static VkSwapchainKHR chain;
static uint32_t fam, nimg, cur;
static VkExtent2D ext;
static VkImage img[NIMG], zimg, timg;
static VkImageView iv[NIMG], zview, tview;
static VkFramebuffer fb[NIMG];
static VkSemaphore got[2], done[NIMG];
static VkFence busy[2];
static VkCommandPool pool;
static VkCommandBuffer cb[2];
static VkRenderPass pass;
static VkPipelineLayout layout;
static VkPipeline pipe;
static VkShaderModule vsm, fsm;
static VkBuffer buf;
static VkDeviceMemory mbuf, mz, mt;
static VkSampler samp;
static VkDescriptorSetLayout dsl;
static VkDescriptorPool dpool;
static VkDescriptorSet dset;

static int bad(VkResult r, const char *what)
{
    if (r >= 0) return 0;
    if (!l_note[0]) say(l_note, "%s failed: Vulkan error %d", (LPSTR)what, (int)r);
    return 1;
}

static uint32_t memtype(uint32_t bits, VkMemoryPropertyFlags want)
{
    VkPhysicalDeviceMemoryProperties m;
    uint32_t i;
    p_vkGetPhysicalDeviceMemoryProperties(pd, &m);
    for (i = 0; i < m.memoryTypeCount; i++)
        if ((bits >> i & 1) && (m.memoryTypes[i].propertyFlags & want) == want) return i;
    return 0;
}

static int alloc(VkMemoryRequirements *r, VkMemoryPropertyFlags want, VkDeviceMemory *m)
{
    VkMemoryAllocateInfo a = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    a.allocationSize = r->size;
    a.memoryTypeIndex = memtype(r->memoryTypeBits, want);
    return !bad(p_vkAllocateMemory(dev, &a, NULL, m), "Memory");
}

static int image(VkFormat f, uint32_t w, uint32_t h, VkImageUsageFlags use, VkImageAspectFlags asp, VkImage *i,
                 VkDeviceMemory *m, VkImageView *v)
{
    VkImageCreateInfo c = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    VkImageViewCreateInfo vc = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    VkMemoryRequirements r;
    c.imageType = VK_IMAGE_TYPE_2D;
    c.format = vc.format = f;
    c.extent.width = w; c.extent.height = h; c.extent.depth = 1;
    c.mipLevels = c.arrayLayers = 1;
    c.samples = VK_SAMPLE_COUNT_1_BIT;
    c.tiling = VK_IMAGE_TILING_OPTIMAL;
    c.usage = use;
    if (bad(p_vkCreateImage(dev, &c, NULL, i), "An image")) return 0;
    p_vkGetImageMemoryRequirements(dev, *i, &r);
    if (!alloc(&r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m) || bad(p_vkBindImageMemory(dev, *i, *m, 0), "An image")) return 0;
    vc.image = *i;
    vc.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vc.subresourceRange.aspectMask = asp;
    vc.subresourceRange.levelCount = vc.subresourceRange.layerCount = 1;
    return !bad(p_vkCreateImageView(dev, &vc, NULL, v), "An image view");
}

/* instance, device, queue and surface */
static int open_device(void)
{
    static const char *const ie[] = { "VK_KHR_surface", "VK_KHR_win32_surface" }, *const de[] = { "VK_KHR_swapchain" };
    static const char *const kinds[] = { "other", "integrated graphics", "graphics card", "virtual graphics", "processor" };
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkWin32SurfaceCreateInfoKHR sci = { VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR };
    VkDeviceQueueCreateInfo q = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    PFN_vkCreateInstance ci;
    VkPhysicalDevice g[8];
    VkQueueFamilyProperties qf[16];
    static VkPhysicalDeviceProperties pp;
    uint32_t n = 8, nq, i, k;
    float one = 1;
    VkResult r;
    int miss = 0;

    if (!lib) lib = LoadLibraryA("VULKAN-1.DLL");
    gipa = lib ? (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(lib, "vkGetInstanceProcAddr") : NULL;
    ci = gipa ? (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance") : NULL;
    if (!ci) {
        say(l_note, "VULKAN-1.DLL is not on this computer.");
        return 0;
    }
    app.pApplicationName = APP_NAME;
    app.apiVersion = VK_API_VERSION_1_0;
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = ie;
    r = ci(&ici, NULL, &inst);
    if (r < 0) {
        inst = NULL;
        if (r == VK_ERROR_INCOMPATIBLE_DRIVER && simd_why()) say(l_note, "Vulkan needs SSE2: %s.", (LPSTR)simd_why());
        else say(l_note, r == VK_ERROR_INCOMPATIBLE_DRIVER ? "No Vulkan driver is installed." : "No Vulkan instance: error %d", (int)r);
        return 0;
    }
#define FN(n) if (!(p_##n = (PFN_##n)gipa(inst, #n))) miss++;
    INST(FN)
    if (miss) {
        say(l_note, "The Vulkan driver lacks %d functions.", miss);
        return 0;
    }
    sci.hinstance = GetModuleHandleA(NULL);
    sci.hwnd = view;
    if (bad(p_vkCreateWin32SurfaceKHR(inst, &sci, NULL, &surf), "The window's surface")) return 0;
    r = p_vkEnumeratePhysicalDevices(inst, &n, g);
    if (r < 0 || !n) {
        say(l_note, "Vulkan has no device.");
        return 0;
    }
    for (i = 0; i < n && !pd; i++) {
        nq = 16;
        p_vkGetPhysicalDeviceQueueFamilyProperties(g[i], &nq, qf);
        for (k = 0; k < nq && !pd; k++) {
            VkBool32 can = 0;
            p_vkGetPhysicalDeviceSurfaceSupportKHR(g[i], k, surf, &can);
            if (can && (qf[k].queueFlags & VK_QUEUE_GRAPHICS_BIT)) { pd = g[i]; fam = k; }
        }
    }
    if (!pd) {
        say(l_note, "No Vulkan device draws in windows.");
        return 0;
    }
    p_vkGetPhysicalDeviceProperties(pd, &pp);
    say(l_api, "Vulkan %d.%d.%d, driver %08X", VK_API_VERSION_MAJOR(pp.apiVersion), VK_API_VERSION_MINOR(pp.apiVersion),
        VK_API_VERSION_PATCH(pp.apiVersion), pp.driverVersion);
    say(l_dev, "%s (%s), %04X:%04X", (LPSTR)pp.deviceName, (LPSTR)kinds[pp.deviceType <= 4 ? pp.deviceType : 0], pp.vendorID,
        pp.deviceID);
    q.queueFamilyIndex = fam;
    q.queueCount = 1;
    q.pQueuePriorities = &one;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &q;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = de;
    if (bad(p_vkCreateDevice(pd, &dci, NULL, &dev), "The device")) return 0;
#undef FN
#define FN(n) if (!(p_##n = (PFN_##n)p_vkGetDeviceProcAddr(dev, #n))) miss++;
    DEV(FN)
#undef FN
    if (miss) {
        say(l_note, "The Vulkan device lacks %d functions.", miss);
        return 0;
    }
    p_vkGetDeviceQueue(dev, fam, 0, &queue);
    return 1;
}

static int open_chain(VkFormat *cf)
{
    VkSwapchainCreateInfoKHR c = { VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    VkImageViewCreateInfo vc = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    VkSurfaceCapabilitiesKHR s;
    VkSurfaceFormatKHR f[16];
    VkPresentModeKHR m[8];
    uint32_t nf = 16, nm = 8, i;

    if (bad(p_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &s), "The surface") ||
        bad(p_vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, f), "The surface") ||
        bad(p_vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surf, &nm, m), "The surface")) return 0;
    c.imageFormat = f[0].format;
    c.imageColorSpace = f[0].colorSpace;
    for (i = 0; i < nf; i++)
        if (f[i].format == VK_FORMAT_B8G8R8A8_UNORM || f[i].format == VK_FORMAT_R8G8B8A8_UNORM) {
            c.imageFormat = f[i].format;
            c.imageColorSpace = f[i].colorSpace;
            break;
        }
    c.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    for (i = 0; i < nm && !vsync; i++)
        if (m[i] == VK_PRESENT_MODE_IMMEDIATE_KHR || (m[i] == VK_PRESENT_MODE_MAILBOX_KHR && c.presentMode == VK_PRESENT_MODE_FIFO_KHR))
            c.presentMode = m[i];
    ext.width = vw; ext.height = vh;
    if (s.currentExtent.width != 0xFFFFFFFF) ext = s.currentExtent;
    c.surface = surf;
    c.minImageCount = s.minImageCount < 3 ? 3 : s.minImageCount;
    if (s.maxImageCount && c.minImageCount > s.maxImageCount) c.minImageCount = s.maxImageCount;
    c.imageExtent = ext;
    c.imageArrayLayers = 1;
    c.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    c.preTransform = s.currentTransform;
    c.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(s.supportedCompositeAlpha & c.compositeAlpha)) c.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    c.clipped = VK_TRUE;
    if (bad(p_vkCreateSwapchainKHR(dev, &c, NULL, &chain), "The swapchain")) return 0;
    nimg = NIMG;
    if (bad(p_vkGetSwapchainImagesKHR(dev, chain, &nimg, img), "The swapchain")) return 0;
    vc.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vc.format = c.imageFormat;
    vc.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vc.subresourceRange.levelCount = vc.subresourceRange.layerCount = 1;
    for (i = 0; i < nimg; i++) {
        vc.image = img[i];
        if (bad(p_vkCreateImageView(dev, &vc, NULL, &iv[i]), "An image view")) return 0;
    }
    *cf = c.imageFormat;
    return 1;
}

static int open_pass(VkFormat cf)
{
    static const VkFormat zf[] = { VK_FORMAT_D32_SFLOAT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D16_UNORM };
    VkAttachmentDescription a[2] = { { 0 } };
    VkAttachmentReference c = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL },
                          z = { 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
    VkSubpassDescription s = { 0 };
    VkSubpassDependency d = { VK_SUBPASS_EXTERNAL };
    VkRenderPassCreateInfo r = { VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    VkFramebufferCreateInfo f = { VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    VkFormatProperties fp;
    uint32_t i;

    for (i = 0; i < 2; i++) {
        p_vkGetPhysicalDeviceFormatProperties(pd, zf[i], &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) break;
    }
    if (!image(zf[i], ext.width, ext.height, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, &zimg,
               &mz, &zview)) return 0;
    a[0].format = cf;
    a[1].format = zf[i];
    a[0].samples = a[1].samples = VK_SAMPLE_COUNT_1_BIT;
    a[0].loadOp = a[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a[1].storeOp = a[1].stencilStoreOp = a[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a[0].stencilLoadOp = a[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    a[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    s.colorAttachmentCount = 1;
    s.pColorAttachments = &c;
    s.pDepthStencilAttachment = &z;
    d.srcStageMask = d.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    d.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    d.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    r.attachmentCount = 2;
    r.pAttachments = a;
    r.subpassCount = 1;
    r.pSubpasses = &s;
    r.dependencyCount = 1;
    r.pDependencies = &d;
    if (bad(p_vkCreateRenderPass(dev, &r, NULL, &pass), "The render pass")) return 0;
    for (i = 0; i < nimg; i++) {
        VkImageView v[2] = { iv[i], zview };
        f.renderPass = pass;
        f.attachmentCount = 2;
        f.pAttachments = v;
        f.width = ext.width; f.height = ext.height; f.layers = 1;
        if (bad(p_vkCreateFramebuffer(dev, &f, NULL, &fb[i]), "A framebuffer")) return 0;
    }
    return 1;
}

static VkShaderModule module(const uint32_t *code, uint32_t size)
{
    VkShaderModuleCreateInfo c = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    VkShaderModule m = VK_NULL_HANDLE;
    c.codeSize = size;
    c.pCode = code;
    bad(p_vkCreateShaderModule(dev, &c, NULL, &m), "A shader");
    return m;
}

static int open_pipe(void)
{
    VkDescriptorSetLayoutBinding b = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
    VkDescriptorSetLayoutCreateInfo dl = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    VkPushConstantRange pc = { VK_SHADER_STAGE_VERTEX_BIT, 0, 128 };
    VkPipelineLayoutCreateInfo pl = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    VkPipelineShaderStageCreateInfo st[2] = { { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO },
                                              { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO } };
    VkVertexInputBindingDescription vb = { 0, sizeof(VTX), VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription va[3] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(VTX, x) },
        { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(VTX, nx) }, { 2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(VTX, u) } };
    VkPipelineVertexInputStateCreateInfo vi = { VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia = { VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    VkPipelineViewportStateCreateInfo vp = { VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    VkPipelineRasterizationStateCreateInfo rs = { VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    VkPipelineMultisampleStateCreateInfo ms = { VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    VkPipelineDepthStencilStateCreateInfo ds = { VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState ba = { 0 };
    VkPipelineColorBlendStateCreateInfo bs = { VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    VkGraphicsPipelineCreateInfo g = { VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    VkViewport v = { 0 };
    VkRect2D sc = { { 0 } };

    dl.bindingCount = 1;
    dl.pBindings = &b;
    if (bad(p_vkCreateDescriptorSetLayout(dev, &dl, NULL, &dsl), "The descriptor layout")) return 0;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &dsl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    if (bad(p_vkCreatePipelineLayout(dev, &pl, NULL, &layout), "The pipeline layout")) return 0;
    vsm = module(spv_vert, sizeof(spv_vert));
    fsm = module(spv_frag, sizeof(spv_frag));
    if (!vsm || !fsm) return 0;
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = vsm;
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fsm;
    st[0].pName = st[1].pName = "main";
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &vb;
    vi.vertexAttributeDescriptionCount = 3;
    vi.pVertexAttributeDescriptions = va;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    v.width = (float)ext.width; v.height = (float)ext.height; v.maxDepth = 1;
    sc.extent = ext;
    vp.viewportCount = vp.scissorCount = 1;
    vp.pViewports = &v;
    vp.pScissors = &sc;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    ds.depthTestEnable = ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = VK_COMPARE_OP_LESS;
    ba.colorWriteMask = 15;
    bs.attachmentCount = 1;
    bs.pAttachments = &ba;
    g.stageCount = 2;
    g.pStages = st;
    g.pVertexInputState = &vi;
    g.pInputAssemblyState = &ia;
    g.pViewportState = &vp;
    g.pRasterizationState = &rs;
    g.pMultisampleState = &ms;
    g.pDepthStencilState = &ds;
    g.pColorBlendState = &bs;
    g.layout = layout;
    g.renderPass = pass;
    return !bad(p_vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &g, NULL, &pipe), "The pipeline");
}

/* one buffer: cube, ring, their indices, the texture on its way */
#define O_RING sizeof(cube)
#define O_CUBEI (O_RING + sizeof(ring))
#define O_RINGI (O_CUBEI + sizeof(cubei))
#define O_TEX ((O_RINGI + sizeof(ringi) + 255) & ~255)

static int open_data(void)
{
    VkBufferCreateInfo c = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    VkMemoryRequirements r;
    VkCommandPoolCreateInfo p = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    VkCommandBufferAllocateInfo a = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkImageMemoryBarrier b = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    VkBufferImageCopy cp = { O_TEX };
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkSamplerCreateInfo s = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1 };
    VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    VkDescriptorSetAllocateInfo da = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    VkDescriptorImageInfo di;
    VkWriteDescriptorSet w = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    VkSemaphoreCreateInfo sc = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
    VkFenceCreateInfo fc = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    BYTE *m;
    uint32_t i;

    c.size = O_TEX + sizeof(tex);
    c.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    if (bad(p_vkCreateBuffer(dev, &c, NULL, &buf), "A buffer")) return 0;
    p_vkGetBufferMemoryRequirements(dev, buf, &r);
    if (!alloc(&r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &mbuf) ||
        bad(p_vkBindBufferMemory(dev, buf, mbuf, 0), "A buffer") ||
        bad(p_vkMapMemory(dev, mbuf, 0, VK_WHOLE_SIZE, 0, (void **)&m), "Mapping")) return 0;
    memcpy(m, cube, sizeof(cube));
    memcpy(m + O_RING, ring, sizeof(ring));
    memcpy(m + O_CUBEI, cubei, sizeof(cubei));
    memcpy(m + O_RINGI, ringi, sizeof(ringi));
    memcpy(m + O_TEX, tex, sizeof(tex));
    if (!image(VK_FORMAT_B8G8R8A8_UNORM, TEXN, TEXN, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
               VK_IMAGE_ASPECT_COLOR_BIT, &timg, &mt, &tview)) return 0;
    p.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    p.queueFamilyIndex = fam;
    if (bad(p_vkCreateCommandPool(dev, &p, NULL, &pool), "The command pool")) return 0;
    a.commandPool = pool;
    a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    a.commandBufferCount = 2;
    if (bad(p_vkAllocateCommandBuffers(dev, &a, cb), "A command buffer")) return 0;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    p_vkBeginCommandBuffer(cb[0], &bi);
    b.image = timg;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange.aspectMask = cp.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = b.subresourceRange.layerCount = cp.imageSubresource.layerCount = 1;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    p_vkCmdPipelineBarrier(cb[0], VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    cp.imageExtent.width = cp.imageExtent.height = TEXN;
    cp.imageExtent.depth = 1;
    p_vkCmdCopyBufferToImage(cb[0], buf, timg, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &cp);
    b.oldLayout = b.newLayout;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = b.dstAccessMask;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    p_vkCmdPipelineBarrier(cb[0], VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, NULL, 0, NULL, 1, &b);
    if (bad(p_vkEndCommandBuffer(cb[0]), "The first commands")) return 0;
    si.commandBufferCount = 1;
    si.pCommandBuffers = cb;
    if (bad(p_vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "The first commands") || bad(p_vkDeviceWaitIdle(dev), "Waiting")) return 0;
    s.magFilter = s.minFilter = VK_FILTER_LINEAR;
    if (bad(p_vkCreateSampler(dev, &s, NULL, &samp), "The sampler")) return 0;
    dp.maxSets = 1;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &ps;
    if (bad(p_vkCreateDescriptorPool(dev, &dp, NULL, &dpool), "The descriptor pool")) return 0;
    da.descriptorPool = dpool;
    da.descriptorSetCount = 1;
    da.pSetLayouts = &dsl;
    if (bad(p_vkAllocateDescriptorSets(dev, &da, &dset), "The descriptor set")) return 0;
    di.sampler = samp;
    di.imageView = tview;
    di.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    w.dstSet = dset;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &di;
    p_vkUpdateDescriptorSets(dev, 1, &w, 0, NULL);
    fc.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (i = 0; i < 2; i++)
        if (bad(p_vkCreateSemaphore(dev, &sc, NULL, &got[i]), "A semaphore") ||
            bad(p_vkCreateFence(dev, &fc, NULL, &busy[i]), "A fence")) return 0;
    for (i = 0; i < nimg; i++) if (bad(p_vkCreateSemaphore(dev, &sc, NULL, &done[i]), "A semaphore")) return 0;
    return 1;
}

static int vk_start(void)
{
    VkFormat cf;
    return open_device() && open_chain(&cf) && open_pass(cf) && open_pipe() && open_data();
}

static int vk_frame(float t)
{
    VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    VkRenderPassBeginInfo rb = { VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
    VkClearValue cv[2];
    VkPipelineStageFlags at = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
    VkPresentInfoKHR pi = { VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
    VkCommandBuffer c = cb[cur];
    uint32_t n = 0, i;
    float k[32];
    VkResult r;

    if (bad(p_vkWaitForFences(dev, 1, &busy[cur], VK_TRUE, ~0ull), "Waiting for the last picture")) return 0;
    r = p_vkAcquireNextImageKHR(dev, chain, ~0ull, got[cur], VK_NULL_HANDLE, &n);
    if (r == VK_TIMEOUT || r == VK_NOT_READY) { say(l_note, "No picture came back within 10 seconds."); return 0; }
    if (bad(r, "The next picture") || bad(p_vkResetFences(dev, 1, &busy[cur]), "A fence")) return 0;
    p_vkResetCommandBuffer(c, 0);
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    p_vkBeginCommandBuffer(c, &bi);
    cv[0].color.float32[0] = CLEAR_R; cv[0].color.float32[1] = CLEAR_G;
    cv[0].color.float32[2] = CLEAR_B; cv[0].color.float32[3] = 1;
    cv[1].depthStencil.depth = 1;
    cv[1].depthStencil.stencil = 0;
    rb.renderPass = pass;
    rb.framebuffer = fb[n];
    rb.renderArea.extent = ext;
    rb.clearValueCount = 2;
    rb.pClearValues = cv;
    p_vkCmdBeginRenderPass(c, &rb, VK_SUBPASS_CONTENTS_INLINE);
    p_vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    p_vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &dset, 0, NULL);
    m_persp(k, (float)ext.width / ext.height, 1, 1);
    for (i = 0; i < 2; i++) {
        VkDeviceSize o = i ? O_RING : 0;
        m_model(k + 16, t, i);
        k[31] = (float)i;               /* the ring's own colours */
        p_vkCmdPushConstants(c, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, 128, k);
        p_vkCmdBindVertexBuffers(c, 0, 1, &buf, &o);
        p_vkCmdBindIndexBuffer(c, buf, i ? O_RINGI : O_CUBEI, VK_INDEX_TYPE_UINT16);
        p_vkCmdDrawIndexed(c, i ? NRINGI : NCUBEI, 1, 0, 0, 0);
    }
    p_vkCmdEndRenderPass(c);
    if (bad(p_vkEndCommandBuffer(c), "The commands")) return 0;
    si.waitSemaphoreCount = si.commandBufferCount = si.signalSemaphoreCount = 1;
    si.pWaitSemaphores = &got[cur];
    si.pWaitDstStageMask = &at;
    si.pCommandBuffers = &c;
    si.pSignalSemaphores = &done[n];
    if (bad(p_vkQueueSubmit(queue, 1, &si, busy[cur]), "Submitting")) return 0;
    pi.waitSemaphoreCount = pi.swapchainCount = 1;
    pi.pWaitSemaphores = &done[n];
    pi.pSwapchains = &chain;
    pi.pImageIndices = &n;
    if (bad(p_vkQueuePresentKHR(queue, &pi), "Presenting")) return 0;
    cur ^= 1;
    return 1;
}

static void vk_stop(void)
{
    uint32_t i;
    if (dev && p_vkDestroyDevice) {
#define END(f, x) if (x) { f(dev, x, NULL); x = VK_NULL_HANDLE; }
        if (p_vkDeviceWaitIdle) p_vkDeviceWaitIdle(dev);
        for (i = 0; i < 2; i++) { END(p_vkDestroySemaphore, got[i]) END(p_vkDestroyFence, busy[i]) }
        for (i = 0; i < NIMG; i++) {
            END(p_vkDestroySemaphore, done[i]) END(p_vkDestroyFramebuffer, fb[i]) END(p_vkDestroyImageView, iv[i])
        }
        END(p_vkDestroyDescriptorPool, dpool) END(p_vkDestroySampler, samp) END(p_vkDestroyCommandPool, pool)
        END(p_vkDestroyImageView, tview) END(p_vkDestroyImage, timg) END(p_vkFreeMemory, mt)
        END(p_vkDestroyBuffer, buf) END(p_vkFreeMemory, mbuf)
        END(p_vkDestroyPipeline, pipe) END(p_vkDestroyShaderModule, vsm) END(p_vkDestroyShaderModule, fsm)
        END(p_vkDestroyPipelineLayout, layout) END(p_vkDestroyDescriptorSetLayout, dsl) END(p_vkDestroyRenderPass, pass)
        END(p_vkDestroyImageView, zview) END(p_vkDestroyImage, zimg) END(p_vkFreeMemory, mz)
        END(p_vkDestroySwapchainKHR, chain)
        p_vkDestroyDevice(dev, NULL);
    }
    dev = NULL;
    if (inst) {
        if (surf && p_vkDestroySurfaceKHR) p_vkDestroySurfaceKHR(inst, surf, NULL);
        if (p_vkDestroyInstance) p_vkDestroyInstance(inst, NULL);
    }
    surf = VK_NULL_HANDLE;
    inst = NULL;
    pd = NULL;
    cur = 0;
}

const SCENE s_vk = { vk_start, vk_frame, vk_stop };
