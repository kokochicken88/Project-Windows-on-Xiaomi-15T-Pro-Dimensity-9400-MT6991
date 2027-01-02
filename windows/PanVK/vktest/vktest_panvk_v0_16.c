/*
 * vktest_panvk_v0_16 - Vulkan test for PanVK on KlimtGpu (pIMP G6), no Vulkan loader needed.
 * Built by mingw with panvk-win v0.16 (step 7 of build_panvk_win_v0_16.sh).
 * v0.16: G7 4096 indirect draws in one command, each with its own firstInstance that picks per-instance
 *   attributes (Minecraft 26.3+ draws its terrain like this): every cell is checked, then timed;
 *   G8 one draw with a million vertices, timed.  "--draws-only" runs just these (install_panvk uses it to
 *   find out which way of handing over firstInstance works on this GPU, see kgdrm_instance_mode()).
 * v0.10: G4 depth buffer (D16), G5 optimal texture via vkCmdCopyBufferToImage, G6 LINEAR host-written
 *   texture - the features vkcube uses on top of v0.8 (vkcube hung the fragment queue on the phone).
 *
 * v0.8: v0.7 on the phone: compute PASS, the first render pass never finished (TDR, device removed).
 *   Graphics is now done in stages, simplest first, one submission each, and stops at the first stage
 *   that does not complete (a TDR removes the device, so later stages could not run anyway):
 *     G1  render pass that only clears (loadOp CLEAR, no draw)       - fragment queue, no tiling
 *     G2  vkCmdClearColorImage                                        - Mesa meta clear
 *     G3  solid triangle + colour triangle (the v0.7 offscreen test)  - vertex/tiler + fragment
 *   A stage counts as not completed when its readback is still the 0x33 fill pattern (after a TDR the
 *   fence still reads signalled).  "--gfx-only" runs only device setup + the graphics stages (the test
 *   script uses it for the PANVK_DEBUG=trace run).  Exit code 3 = a graphics stage did not complete.
 *
 *   1. instance, device, queue (as v0.6)
 *   2. transfer: vkCmdFillBuffer + vkCmdCopyBuffer over 1 MB, 100 submit + wait round trips (as v0.6)
 *   3. compute (v0.7): two SPIR-V compute shaders through the PanVK shader compiler
 *        fill_v0_7.comp    d[i] = i * 3 + 7 for 262144 words (4096 workgroups of 64)
 *        reduce_v0_7.comp  per-workgroup sum of those words through shared memory + barrier()
 *      every word and every sum is checked on the CPU
 *   4. offscreen triangle (v0.7): dynamic rendering into a 256x256 RGBA8 image (optimal tiling),
 *      cleared blue; pass A draws a solid red triangle (exact pixel check: only red/blue pixels, red count
 *      against the CPU rasterisation of the same triangle), pass B draws it with interpolated vertex
 *      colours (centroid ~ 1/3 each); pass B is saved as vktest_triangle_v0_16.bmp
 *   5. window (v0.7): VK_KHR_win32_surface + VK_KHR_swapchain on a 720x720 window, rotating triangle for
 *      10 s (tap the window to stop early); frames / FPS; one frame is read back from the window with GDI
 *      (vktest_window_v0_16.bmp).  KlimtGpu is render-only: Mesa's win32 WSI copies every frame to a host
 *      buffer and StretchBlt()s it (CPU path; needs the v0.7 Mesa patch for the fence wait).
 *
 * KG_HOST_TEST build (Linux, pIMP container check only): same code through libvulkan.so.1 with the
 * Khronos validation layer and VK_EXT_headless_surface; every validation message counts as a failure.
 * usage: vktest_panvk_v0_16.exe [path\to\libvulkan_panfrost.dll]       exit 0 = PASS
 *
 * Copyright (c) 2026 Ko_KO_CHICKEN
 * SPDX-License-Identifier: MIT
 */
#define VK_NO_PROTOTYPES
#ifdef KG_HOST_TEST
#include <dlfcn.h>
#include <time.h>
#include <unistd.h>
#else
#define WIN32_LEAN_AND_MEAN
#define VK_USE_PLATFORM_WIN32_KHR
#include <windows.h>
#endif
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <vulkan/vulkan_core.h>
#ifndef KG_HOST_TEST
#include <vulkan/vulkan_win32.h>
#endif
#include "vktest_shaders_v0_7.h"
#include "vktest_shaders_v0_10.h"
#include "vktest_shaders_v0_16.h"

/* ------------------------------------------------------------------ output */
static FILE *g_log;
static int g_fails;
static int g_gfx_dead;          /* v0.8: a graphics stage did not complete -> skip the rest */
#ifdef KG_HOST_TEST
static int g_val_msgs;          /* host test: validation messages */
#endif
static char g_dir[1024];        /* folder for the .log / .bmp files */

static void
out(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vprintf(fmt, ap);
   va_end(ap);
   fflush(stdout);
   if (g_log) {
      va_start(ap, fmt);
      vfprintf(g_log, fmt, ap);
      va_end(ap);
      fflush(g_log);
   }
}

static int
check(const char *what, VkResult r)
{
   out("  %-46s %s (%d)\n", what, r == VK_SUCCESS ? "PASS" : "FAIL", (int)r);
   if (r != VK_SUCCESS)
      g_fails++;
   return r == VK_SUCCESS;
}

static int
expect(const char *what, int ok, const char *detail)
{
   out("  %-46s %s  %s\n", what, ok ? "PASS" : "FAIL", detail ? detail : "");
   if (!ok)
      g_fails++;
   return ok;
}

static void
info(const char *what, const char *detail)
{
   out("  %-46s INFO  %s\n", what, detail);
}

static uint64_t
now_ms(void)
{
#ifdef KG_HOST_TEST
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (uint64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#else
   return GetTickCount64();
#endif
}

static double
now_msf(void)
{
#ifdef KG_HOST_TEST
   struct timespec ts;
   clock_gettime(CLOCK_MONOTONIC, &ts);
   return (double)ts.tv_sec * 1e3 + (double)ts.tv_nsec / 1e6;
#else
   LARGE_INTEGER c, f;
   QueryPerformanceCounter(&c);
   QueryPerformanceFrequency(&f);
   return (double)c.QuadPart * 1e3 / (double)f.QuadPart;
#endif
}

static VKAPI_ATTR VkBool32 VKAPI_CALL
dbg_cb(VkDebugUtilsMessageSeverityFlagBitsEXT sev, VkDebugUtilsMessageTypeFlagsEXT type,
       const VkDebugUtilsMessengerCallbackDataEXT *d, void *user)
{
   (void)user;
#ifdef KG_HOST_TEST
   if ((type & VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT) &&
       sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
      g_val_msgs++;
   if (sev < VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT)
      return VK_FALSE;                  /* host: lavapipe/loader chatter */
#else
   (void)type;
#endif
   out("    [vk %s] %s\n",
       sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT ? "error" :
       sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT ? "warning" :
       sev >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT ? "info" : "verbose",
       (d && d->pMessage) ? d->pMessage : "(no text)");
   return VK_FALSE;
}

/* ------------------------------------------------------------------ function tables */
#define INST_FUNCS(X) \
   X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
   X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) \
   X(vkGetPhysicalDeviceFormatProperties) X(vkGetPhysicalDeviceFeatures2) X(vkCreateDevice) \
   X(vkGetDeviceProcAddr) X(vkEnumerateDeviceExtensionProperties) X(vkDestroySurfaceKHR) \
   X(vkGetPhysicalDeviceSurfaceSupportKHR) X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
   X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)

#define DEV_FUNCS(X) \
   X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkCreateBuffer) X(vkDestroyBuffer) \
   X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) \
   X(vkMapMemory) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) \
   X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) X(vkCmdFillBuffer) \
   X(vkCmdCopyBuffer) X(vkCmdPipelineBarrier) X(vkQueueSubmit) X(vkCreateFence) X(vkDestroyFence) \
   X(vkWaitForFences) X(vkResetFences) X(vkDeviceWaitIdle) X(vkCreateShaderModule) \
   X(vkDestroyShaderModule) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
   X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateComputePipelines) \
   X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateDescriptorPool) \
   X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
   X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDispatch) \
   X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkBindImageMemory) \
   X(vkCreateImageView) X(vkDestroyImageView) X(vkCmdBeginRendering) X(vkCmdEndRendering) \
   X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdCopyImageToBuffer) X(vkCmdClearColorImage) X(vkCreateSampler) X(vkDestroySampler) \
   X(vkCmdCopyBufferToImage) X(vkGetImageSubresourceLayout) \
   X(vkCmdBindVertexBuffers) X(vkCmdBindIndexBuffer) X(vkCmdDrawIndexed) X(vkCmdDrawIndexedIndirect) \
   X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) \
   X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) X(vkQueuePresentKHR)

#define DECL(n) static PFN_##n n;
INST_FUNCS(DECL)
DEV_FUNCS(DECL)
static PFN_vkGetInstanceProcAddr gipa;

static VkInstance inst;
static VkPhysicalDevice pd;
static VkDevice dev;
static VkQueue q;
static VkCommandPool pool;
static VkCommandBuffer cb;
static VkFence fence;
static VkPhysicalDeviceMemoryProperties mp;
static int have_surface_ext, have_swapchain_ext, have_multidraw;

/* ------------------------------------------------------------------ helpers */
static uint32_t
find_mem(uint32_t bits, VkMemoryPropertyFlags want)
{
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want)
         return i;
   return UINT32_MAX;
}

typedef struct {
   VkBuffer b;
   VkDeviceMemory m;
   void *p;
   VkDeviceSize size;
} kbuf;

static int
buf_create(kbuf *k, VkDeviceSize size, VkBufferUsageFlags usage)
{
   memset(k, 0, sizeof(*k));
   k->size = size;
   VkBufferCreateInfo bci = { .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = size, .usage = usage,
                              .sharingMode = VK_SHARING_MODE_EXCLUSIVE };
   if (vkCreateBuffer(dev, &bci, NULL, &k->b) != VK_SUCCESS)
      return 0;
   VkMemoryRequirements mr;
   vkGetBufferMemoryRequirements(dev, k->b, &mr);
   uint32_t t = find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
   if (t == UINT32_MAX)
      return 0;
   VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = t };
   if (vkAllocateMemory(dev, &mai, NULL, &k->m) != VK_SUCCESS)
      return 0;
   if (vkBindBufferMemory(dev, k->b, k->m, 0) != VK_SUCCESS)
      return 0;
   return vkMapMemory(dev, k->m, 0, VK_WHOLE_SIZE, 0, &k->p) == VK_SUCCESS;
}

static void
buf_destroy(kbuf *k)
{
   if (k->b)
      vkDestroyBuffer(dev, k->b, NULL);
   if (k->m)
      vkFreeMemory(dev, k->m, NULL);
   memset(k, 0, sizeof(*k));
}

static void
cb_begin(void)
{
   VkCommandBufferBeginInfo bi = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
                                   .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
   vkResetCommandBuffer(cb, 0);
   vkBeginCommandBuffer(cb, &bi);
}

/* end, submit, wait (ms); returns the wait result */
static VkResult
cb_submit_wait(uint64_t timeout_ms)
{
   VkResult r = vkEndCommandBuffer(cb);
   if (r != VK_SUCCESS)
      return r;
   vkResetFences(dev, 1, &fence);
   VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cb };
   r = vkQueueSubmit(q, 1, &si, fence);
   if (r != VK_SUCCESS)
      return r;
   return vkWaitForFences(dev, 1, &fence, VK_TRUE, timeout_ms * 1000000ull);
}

static void
barrier_mem(VkPipelineStageFlags src, VkAccessFlags sa, VkPipelineStageFlags dst, VkAccessFlags da)
{
   VkMemoryBarrier mb = { .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER, .srcAccessMask = sa, .dstAccessMask = da };
   vkCmdPipelineBarrier(cb, src, dst, 0, 1, &mb, 0, NULL, 0, NULL);
}

static void
barrier_img(VkImage img, VkImageLayout from, VkImageLayout to, VkPipelineStageFlags src, VkAccessFlags sa,
            VkPipelineStageFlags dst, VkAccessFlags da)
{
   VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = sa,
      .dstAccessMask = da, .oldLayout = from, .newLayout = to,
      .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
      .image = img, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
   vkCmdPipelineBarrier(cb, src, dst, 0, 0, NULL, 0, NULL, 1, &b);
}

static VkShaderModule
shader(const uint32_t *code, size_t bytes)
{
   VkShaderModuleCreateInfo ci = { .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = bytes,
                                   .pCode = code };
   VkShaderModule m = VK_NULL_HANDLE;
   if (vkCreateShaderModule(dev, &ci, NULL, &m) != VK_SUCCESS)
      return VK_NULL_HANDLE;
   return m;
}

/* 24-bit bottom-up BMP from RGBA8 (rgba=1) or BGRA8 (rgba=0) pixels with the given row pitch */
static void
save_bmp(const char *name, const uint8_t *px, uint32_t w, uint32_t h, uint32_t pitch, int rgba)
{
   char path[1200];
   snprintf(path, sizeof(path), "%s%s", g_dir, name);
   FILE *f = fopen(path, "wb");
   if (!f) {
      out("    (could not write %s)\n", path);
      return;
   }
   uint32_t row = (w * 3 + 3) & ~3u, img = row * h;
   uint8_t hdr[54] = { 'B', 'M' };
   uint32_t v;
#define P32(o, x) (v = (x), memcpy(hdr + (o), &v, 4))
   P32(2, 54 + img); P32(10, 54); P32(14, 40); P32(18, w); P32(22, h);
   hdr[26] = 1; hdr[28] = 24; P32(34, img);
#undef P32
   fwrite(hdr, 1, 54, f);
   uint8_t *line = calloc(1, row);
   for (uint32_t y = 0; y < h; y++) {
      const uint8_t *s = px + (size_t)(h - 1 - y) * pitch;
      for (uint32_t x = 0; x < w; x++) {
         line[x * 3 + 0] = rgba ? s[x * 4 + 2] : s[x * 4 + 0];
         line[x * 3 + 1] = s[x * 4 + 1];
         line[x * 3 + 2] = rgba ? s[x * 4 + 0] : s[x * 4 + 2];
      }
      fwrite(line, 1, row, f);
   }
   free(line);
   fclose(f);
   out("    saved %s\n", path);
}

/* ------------------------------------------------------------------ graphics pipeline */
typedef struct {
   float color[4];
   float angle;
   float aspect;
   uint32_t mode;
   uint32_t pad;
} tri_pc;

static VkPipelineLayout tri_layout;

static VkPipeline
tri_pipeline(VkFormat fmt)
{
   if (!tri_layout) {
      VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(tri_pc) };
      VkPipelineLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                         .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
      if (vkCreatePipelineLayout(dev, &lci, NULL, &tri_layout) != VK_SUCCESS)
         return VK_NULL_HANDLE;
   }
   VkShaderModule vs = shader(spv_tri_v0_7_vert, sizeof(spv_tri_v0_7_vert));
   VkShaderModule fs = shader(spv_tri_v0_7_frag, sizeof(spv_tri_v0_7_frag));
   VkPipeline p = VK_NULL_HANDLE;
   if (vs && fs) {
      VkPipelineShaderStageCreateInfo st[2] = {
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
           .module = vs, .pName = "main" },
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
           .module = fs, .pName = "main" } };
      VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
      VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                    .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
      VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                               .viewportCount = 1, .scissorCount = 1 };
      VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
         .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
         .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
      VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                  .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
      VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
      VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &ba };
      VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
      VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                              .dynamicStateCount = 2, .pDynamicStates = dyn };
      VkPipelineRenderingCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                           .colorAttachmentCount = 1, .pColorAttachmentFormats = &fmt };
      VkGraphicsPipelineCreateInfo gci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
         .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
         .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs,
         .pDynamicState = &ds, .layout = tri_layout };
      if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gci, NULL, &p) != VK_SUCCESS)
         p = VK_NULL_HANDLE;
   }
   if (vs)
      vkDestroyShaderModule(dev, vs, NULL);
   if (fs)
      vkDestroyShaderModule(dev, fs, NULL);
   return p;
}

static void
tri_draw(VkImageView view, uint32_t w, uint32_t h, const float clear[4], const tri_pc *pc, VkPipeline p)
{
   VkRenderingAttachmentInfo ca = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
   memcpy(ca.clearValue.color.float32, clear, 16);
   VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { w, h } },
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca };
   vkCmdBeginRendering(cb, &ri);
   VkViewport vp = { 0, 0, (float)w, (float)h, 0, 1 };
   VkRect2D sc = { { 0, 0 }, { w, h } };
   vkCmdSetViewport(cb, 0, 1, &vp);
   vkCmdSetScissor(cb, 0, 1, &sc);
   vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
   vkCmdPushConstants(cb, tri_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                      sizeof(*pc), pc);
   vkCmdDraw(cb, 3, 1, 0, 0);
   vkCmdEndRendering(cb);
}

/* ------------------------------------------------------------------ 2. transfer (as v0.6) */
static void
test_transfer(void)
{
   char buf[256];
   const VkDeviceSize SZ = 1 << 20;
   kbuf k;

   out("-- transfer\n");
   if (!expect("host-visible buffer (1 MB)", buf_create(&k, SZ, VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                         VK_BUFFER_USAGE_TRANSFER_SRC_BIT), "")) {
      buf_destroy(&k);
      return;
   }
   volatile uint32_t *p = k.p;
   for (uint32_t i = 0; i < SZ / 4; i++)
      p[i] = 0x11111111;
   cb_begin();
   vkCmdFillBuffer(cb, k.b, 0, SZ / 2, 0xC0FFEE42);
   barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
               VK_ACCESS_TRANSFER_READ_BIT);
   VkBufferCopy cp = { 0, SZ / 2, SZ / 2 };
   vkCmdCopyBuffer(cb, k.b, k.b, 1, &cp);
   barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
               VK_ACCESS_HOST_READ_BIT);
   uint64_t t0 = now_ms();
   VkResult w = cb_submit_wait(5000);
   snprintf(buf, sizeof(buf), "%llu ms", (unsigned long long)(now_ms() - t0));
   expect("fill + copy submit, fence (5 s)", w == VK_SUCCESS, w == VK_SUCCESS ? buf : "TIMEOUT / error");
   uint32_t bad1 = 0, bad2 = 0;
   for (uint32_t i = 0; i < SZ / 4; i++)
      if (p[i] != 0xC0FFEE42) {
         if (i < SZ / 8) bad1++; else bad2++;
      }
   snprintf(buf, sizeof(buf), "first word %08x, wrong words %u", p[0], bad1);
   expect("vkCmdFillBuffer result", bad1 == 0, buf);
   snprintf(buf, sizeof(buf), "word %08x, wrong words %u", p[SZ / 8], bad2);
   expect("vkCmdCopyBuffer result", bad2 == 0, buf);

   int ok = 1;
   t0 = now_ms();
   for (uint32_t i = 0; i < 100 && ok; i++) {
      cb_begin();
      vkCmdFillBuffer(cb, k.b, 0, 4096, i);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      ok = cb_submit_wait(2000) == VK_SUCCESS && p[0] == i;
   }
   snprintf(buf, sizeof(buf), "%llu ms total, last word %u", (unsigned long long)(now_ms() - t0), p[0]);
   expect("100 submit + wait round trips", ok, buf);
   buf_destroy(&k);
}

/* ------------------------------------------------------------------ 3. compute */
static void
test_compute(void)
{
   char buf[256];
   const uint32_t N = 262144, G = N / 64;
   kbuf d, r;
   VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
   VkPipelineLayout pl = VK_NULL_HANDLE;
   VkPipeline pf = VK_NULL_HANDLE, pr = VK_NULL_HANDLE;
   VkDescriptorPool dp = VK_NULL_HANDLE;
   VkShaderModule mf = VK_NULL_HANDLE, mr = VK_NULL_HANDLE;

   out("-- compute\n");
   int ok = buf_create(&d, (VkDeviceSize)N * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
            buf_create(&r, (VkDeviceSize)G * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
   if (!expect("storage buffers (1 MB + 16 KB)", ok, ""))
      goto out;
   memset(d.p, 0x5A, (size_t)N * 4);
   memset(r.p, 0x5A, (size_t)G * 4);

   VkDescriptorSetLayoutBinding bd[2] = {
      { 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL },
      { 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, NULL } };
   VkDescriptorSetLayoutCreateInfo dlci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                            .bindingCount = 2, .pBindings = bd };
   if (!check("vkCreateDescriptorSetLayout", vkCreateDescriptorSetLayout(dev, &dlci, NULL, &dsl)))
      goto out;
   VkPushConstantRange pcr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 12 };
   VkPipelineLayoutCreateInfo plci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                       .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pcr };
   if (!check("vkCreatePipelineLayout (compute)", vkCreatePipelineLayout(dev, &plci, NULL, &pl)))
      goto out;
   mf = shader(spv_fill_v0_7_comp, sizeof(spv_fill_v0_7_comp));
   mr = shader(spv_reduce_v0_7_comp, sizeof(spv_reduce_v0_7_comp));
   if (!expect("vkCreateShaderModule (fill, reduce)", mf && mr, ""))
      goto out;
   VkComputePipelineCreateInfo cpci[2] = {
      { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = mf, .pName = "main" } },
      { .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO, .layout = pl,
        .stage = { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                   .module = mr, .pName = "main" } } };
   VkPipeline pp[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
   uint64_t t0 = now_ms();
   VkResult cr = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 2, cpci, NULL, pp);
   pf = pp[0];
   pr = pp[1];
   snprintf(buf, sizeof(buf), "(%d) %llu ms (shader compiler)", (int)cr, (unsigned long long)(now_ms() - t0));
   if (!expect("vkCreateComputePipelines (2)", cr == VK_SUCCESS, buf))
      goto out;

   VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 };
   VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 1,
                                       .poolSizeCount = 1, .pPoolSizes = &ps };
   if (!check("vkCreateDescriptorPool", vkCreateDescriptorPool(dev, &dpci, NULL, &dp)))
      goto out;
   VkDescriptorSet set;
   VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                        .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
   if (!check("vkAllocateDescriptorSets", vkAllocateDescriptorSets(dev, &dsai, &set)))
      goto out;
   VkDescriptorBufferInfo dbi[2] = { { d.b, 0, VK_WHOLE_SIZE }, { r.b, 0, VK_WHOLE_SIZE } };
   VkWriteDescriptorSet wr[2] = {
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi[0] },
      { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 1, .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, .pBufferInfo = &dbi[1] } };
   vkUpdateDescriptorSets(dev, 2, wr, 0, NULL);

   uint32_t pcv[3] = { 3, 7, N };
   cb_begin();
   vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set, 0, NULL);
   vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pf);
   vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, 12, pcv);
   vkCmdDispatch(cb, G, 1, 1);
   barrier_mem(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
               VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
   vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pr);
   vkCmdDispatch(cb, G, 1, 1);
   barrier_mem(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
               VK_ACCESS_HOST_READ_BIT);
   t0 = now_ms();
   VkResult w = cb_submit_wait(5000);
   snprintf(buf, sizeof(buf), "(%d) %llu ms", (int)w, (unsigned long long)(now_ms() - t0));
   if (!expect("2 dispatches x 4096 groups, fence", w == VK_SUCCESS, buf))
      goto out;

   const uint32_t *pd32 = d.p, *pr32 = r.p;
   uint32_t bad = 0, first = UINT32_MAX;
   for (uint32_t i = 0; i < N; i++)
      if (pd32[i] != i * 3u + 7u) {
         if (first == UINT32_MAX) first = i;
         bad++;
      }
   if (bad)
      snprintf(buf, sizeof(buf), "%u wrong of %u; first at %u: %08x (want %08x)", bad, N, first, pd32[first],
               first * 3u + 7u);
   else
      snprintf(buf, sizeof(buf), "%u words, d[1000] = %u", N, pd32[1000]);
   expect("fill shader result (i*3+7)", bad == 0, buf);
   bad = 0;
   first = UINT32_MAX;
   for (uint32_t g = 0; g < G; g++) {
      uint32_t s = 0;
      for (uint32_t i = g * 64; i < g * 64 + 64; i++)
         s += i * 3u + 7u;
      if (pr32[g] != s) {
         if (first == UINT32_MAX) first = g;
         bad++;
      }
   }
   if (bad)
      snprintf(buf, sizeof(buf), "%u wrong of %u; first group %u: %08x", bad, G, first, pr32[first]);
   else
      snprintf(buf, sizeof(buf), "%u sums, r[0] = %u, r[4095] = %u", G, pr32[0], pr32[G - 1]);
   expect("reduce shader result (shared mem + barrier)", bad == 0, buf);

out:
   if (pf) vkDestroyPipeline(dev, pf, NULL);
   if (pr) vkDestroyPipeline(dev, pr, NULL);
   if (mf) vkDestroyShaderModule(dev, mf, NULL);
   if (mr) vkDestroyShaderModule(dev, mr, NULL);
   if (dp) vkDestroyDescriptorPool(dev, dp, NULL);
   if (pl) vkDestroyPipelineLayout(dev, pl, NULL);
   if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
   buf_destroy(&d);
   buf_destroy(&r);
}

/* ------------------------------------------------------------------ 4. offscreen triangle */
/* CPU reference: pixel centres inside the triangle (same vertices as tri_v0_7.vert, 256x256 viewport) */
static uint32_t
cpu_tri_count(uint32_t W, uint32_t H)
{
   double vx[3] = { 0.0, 0.8, -0.8 }, vy[3] = { -0.8, 0.8, 0.8 }, X[3], Y[3];
   uint32_t n = 0;
   for (int i = 0; i < 3; i++) {
      X[i] = (vx[i] + 1.0) * 0.5 * W;
      Y[i] = (vy[i] + 1.0) * 0.5 * H;
   }
   for (uint32_t y = 0; y < H; y++)
      for (uint32_t x = 0; x < W; x++) {
         double px = x + 0.5, py = y + 0.5, e[3];
         for (int i = 0; i < 3; i++) {
            int j = (i + 1) % 3;
            e[i] = (X[j] - X[i]) * (py - Y[i]) - (Y[j] - Y[i]) * (px - X[i]);
         }
         if ((e[0] >= 0 && e[1] >= 0 && e[2] >= 0) || (e[0] <= 0 && e[1] <= 0 && e[2] <= 0))
            n++;
      }
   return n;
}

static void
test_offscreen(void)
{
   char buf[256];
   const uint32_t W = 256, H = 256;
   const VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
   VkImage img = VK_NULL_HANDLE;
   VkDeviceMemory im = VK_NULL_HANDLE;
   VkImageView view = VK_NULL_HANDLE;
   VkPipeline p = VK_NULL_HANDLE;
   kbuf ra, rb;

   out("-- graphics (offscreen, staged)\n");
   memset(&ra, 0, sizeof(ra));
   memset(&rb, 0, sizeof(rb));
   VkFormatProperties fp;
   vkGetPhysicalDeviceFormatProperties(pd, fmt, &fp);
   if (!expect("R8G8B8A8_UNORM colour attachment (optimal)",
               (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0, ""))
      return;
   VkImageCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
      .format = fmt, .extent = { W, H, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = VK_IMAGE_TILING_OPTIMAL,
      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE, .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED };
   if (!check("vkCreateImage (256x256 RGBA8)", vkCreateImage(dev, &ici, NULL, &img)))
      goto out;
   VkMemoryRequirements mr;
   vkGetImageMemoryRequirements(dev, img, &mr);
   uint32_t t = find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
   if (t == UINT32_MAX)
      t = find_mem(mr.memoryTypeBits, 0);
   VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = t };
   if (!check("image memory + bind", vkAllocateMemory(dev, &mai, NULL, &im)) ||
       !check("vkBindImageMemory", vkBindImageMemory(dev, img, im, 0)))
      goto out;
   VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = img,
      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
   if (!check("vkCreateImageView", vkCreateImageView(dev, &vci, NULL, &view)))
      goto out;
   uint64_t t0 = now_ms();
   p = tri_pipeline(fmt);
   snprintf(buf, sizeof(buf), "%llu ms (shader compiler)", (unsigned long long)(now_ms() - t0));
   if (!expect("vkCreateGraphicsPipelines (dynamic rendering)", p != VK_NULL_HANDLE, buf))
      goto out;
   if (!expect("readback buffers", buf_create(&ra, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT) &&
                                   buf_create(&rb, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT), ""))
      goto out;
   memset(ra.p, 0x33, W * H * 4);
   memset(rb.p, 0x33, W * H * 4);
   VkBufferImageCopy bic = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };

   /* ---- G1: render pass that only clears */
   {
      const float cl[4] = { 0.2f, 0.4f, 0.8f, 1.0f };
      VkRenderingAttachmentInfo ca = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view,
         .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
         .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
      memcpy(ca.clearValue.color.float32, cl, 16);
      VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } },
                             .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca };
      cb_begin();
      barrier_img(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      vkCmdBeginRendering(cb, &ri);
      vkCmdEndRendering(cb);
      barrier_img(img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ra.b, 1, &bic);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      uint64_t tg = now_ms();
      VkResult wg = cb_submit_wait(5000);
      uint32_t good = 0, untouched = 0;
      const uint8_t *px = ra.p;
      for (uint32_t i = 0; i < W * H; i++, px += 4) {
         good += abs(px[0] - 51) <= 1 && abs(px[1] - 102) <= 1 && abs(px[2] - 204) <= 1 && px[3] == 255;
         untouched += px[0] == 0x33 && px[1] == 0x33 && px[2] == 0x33 && px[3] == 0x33;
      }
      snprintf(buf, sizeof(buf), "(%d) %llu ms, %u of %u pixels = 33,66,cc,ff, %u untouched, first %02x%02x%02x%02x",
               (int)wg, (unsigned long long)(now_ms() - tg), good, W * H, untouched,
               ((uint8_t *)ra.p)[0], ((uint8_t *)ra.p)[1], ((uint8_t *)ra.p)[2], ((uint8_t *)ra.p)[3]);
      if (!expect("G1 clear-only render pass", wg == VK_SUCCESS && good == W * H, buf)) {
         if (wg != VK_SUCCESS || untouched) {
            g_gfx_dead = 1;
            out("    G1 did not complete - stopping the graphics tests here\n");
            goto out;
         }
      }
      memset(ra.p, 0x33, W * H * 4);
   }

   /* ---- G2: vkCmdClearColorImage */
   {
      VkClearColorValue cc = { .float32 = { 0.6f, 0.2f, 0.4f, 1.0f } };
      VkImageSubresourceRange rr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
      cb_begin();
      barrier_img(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
      vkCmdClearColorImage(cb, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &cc, 1, &rr);
      barrier_img(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ra.b, 1, &bic);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      uint64_t tg = now_ms();
      VkResult wg = cb_submit_wait(5000);
      uint32_t good = 0, untouched = 0;
      const uint8_t *px = ra.p;
      for (uint32_t i = 0; i < W * H; i++, px += 4) {
         good += abs(px[0] - 153) <= 1 && abs(px[1] - 51) <= 1 && abs(px[2] - 102) <= 1 && px[3] == 255;
         untouched += px[0] == 0x33 && px[1] == 0x33 && px[2] == 0x33 && px[3] == 0x33;
      }
      snprintf(buf, sizeof(buf), "(%d) %llu ms, %u of %u pixels = 99,33,66,ff, %u untouched, first %02x%02x%02x%02x",
               (int)wg, (unsigned long long)(now_ms() - tg), good, W * H, untouched,
               ((uint8_t *)ra.p)[0], ((uint8_t *)ra.p)[1], ((uint8_t *)ra.p)[2], ((uint8_t *)ra.p)[3]);
      if (!expect("G2 vkCmdClearColorImage", wg == VK_SUCCESS && good == W * H, buf)) {
         if (wg != VK_SUCCESS || untouched) {
            g_gfx_dead = 1;
            out("    G2 did not complete - stopping the graphics tests here\n");
            goto out;
         }
      }
      memset(ra.p, 0x33, W * H * 4);
   }

   /* ---- G3: triangles (v0.7 offscreen test) */
   const float blue[4] = { 0, 0, 1, 1 };
   tri_pc pa = { { 1, 0, 0, 1 }, 0, 1, 0, 0 }, pbm = { { 0, 0, 0, 0 }, 0, 1, 1, 0 };
   cb_begin();
   for (int pass = 0; pass < 2; pass++) {
      barrier_img(img, pass ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  pass ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                  pass ? VK_ACCESS_TRANSFER_READ_BIT : 0,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      tri_draw(view, W, H, blue, pass ? &pbm : &pa, p);
      barrier_img(img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, pass ? rb.b : ra.b, 1, &bic);
   }
   barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
               VK_ACCESS_HOST_READ_BIT);
   t0 = now_ms();
   VkResult w = cb_submit_wait(5000);
   snprintf(buf, sizeof(buf), "(%d) %llu ms", (int)w, (unsigned long long)(now_ms() - t0));
   if (!expect("G3 2 render passes + copies, fence", w == VK_SUCCESS, buf)) {
      g_gfx_dead = 1;
      goto out;
   }
   {
      uint32_t untouched = 0;
      const uint8_t *px = ra.p;
      for (uint32_t i = 0; i < W * H; i++, px += 4)
         untouched += px[0] == 0x33 && px[1] == 0x33 && px[2] == 0x33 && px[3] == 0x33;
      if (untouched == W * H) {
         expect("G3 triangle passes completed", 0, "readback untouched (TDR?)");
         g_gfx_dead = 1;
         goto out;
      }
   }

   /* pass A: exact */
   const uint8_t *a = ra.p;
   uint32_t red = 0, bl = 0, other = 0, want = cpu_tri_count(W, H);
   int64_t first_other = -1;
   for (uint32_t i = 0; i < W * H; i++) {
      const uint8_t *px = a + i * 4;
      if (px[0] == 255 && px[1] == 0 && px[2] == 0 && px[3] == 255) red++;
      else if (px[0] == 0 && px[1] == 0 && px[2] == 255 && px[3] == 255) bl++;
      else { other++; if (first_other < 0) first_other = i; }
   }
   if (other)
      snprintf(buf, sizeof(buf), "red %u blue %u other %u (first at %lld: %02x%02x%02x%02x)", red, bl, other,
               (long long)first_other, a[first_other * 4], a[first_other * 4 + 1], a[first_other * 4 + 2],
               a[first_other * 4 + 3]);
   else
      snprintf(buf, sizeof(buf), "red %u blue %u, no other colour", red, bl);
   expect("solid pass: only clear and triangle colours", other == 0, buf);
   int32_t diff = (int32_t)red - (int32_t)want;
   snprintf(buf, sizeof(buf), "red %u, CPU rasterisation %u (diff %d)", red, want, diff);
   expect("solid pass: triangle area", diff >= -(int32_t)(want / 100) && diff <= (int32_t)(want / 100), buf);
   const uint8_t *c0 = a, *cc = a + (140 * W + 128) * 4, *c1 = a + (W * H - 1) * 4;
   snprintf(buf, sizeof(buf), "(0,0) %02x%02x%02x  (128,140) %02x%02x%02x  (255,255) %02x%02x%02x",
            c0[0], c0[1], c0[2], cc[0], cc[1], cc[2], c1[0], c1[1], c1[2]);
   expect("solid pass: corners blue, centre red", c0[2] == 255 && c1[2] == 255 && cc[0] == 255 && cc[2] == 0, buf);

   /* pass B: interpolation */
   const uint8_t *b = rb.p, *g = b + (162 * W + 128) * 4, *b0 = b, *b1 = b + (W * H - 1) * 4;
   int close3 = abs(g[0] - 85) <= 6 && abs(g[1] - 85) <= 6 && abs(g[2] - 85) <= 6;
   snprintf(buf, sizeof(buf), "centroid (128,162) = %u,%u,%u (want ~85 each); corners %02x%02x%02x %02x%02x%02x",
            g[0], g[1], g[2], b0[0], b0[1], b0[2], b1[0], b1[1], b1[2]);
   expect("colour pass: interpolated vertex colours", close3 && b0[2] == 255 && b0[0] == 0 && b1[2] == 255, buf);
   save_bmp("vktest_triangle_v0_16.bmp", b, W, H, W * 4, 1);

out:
   if (p) vkDestroyPipeline(dev, p, NULL);
   if (view) vkDestroyImageView(dev, view, NULL);
   if (img) vkDestroyImage(dev, img, NULL);
   if (im) vkFreeMemory(dev, im, NULL);
   buf_destroy(&ra);
   buf_destroy(&rb);
}

/* ------------------------------------------------------------------ 4b. depth + texture (v0.10) */
/* v0.10: vkcube (depth buffer + sampled texture) hung the fragment queue on the phone while every v0.8 stage
 * passed, so the two things vkcube adds are tested on their own:
 *   G4  D16_UNORM depth buffer, depth test LESS: three overlapping rectangles at z 0.5 / 0.7 / 0.3
 *   G5  8x8 checker texture, optimal tiling, uploaded with vkCmdCopyBufferToImage, sampled NEAREST
 *   G6  the same texture as a LINEAR-tiled host-visible image written by the CPU (vkcube's default path) */
typedef struct {
   float color[4];
   float rect[4];
   float z;
   float pad[3];
} rect_pc;

static VkPipeline
rect_pipeline(VkPipelineLayout layout, const uint32_t *fs, size_t fs_size, VkFormat cfmt, VkFormat dfmt)
{
   VkShaderModule vm = shader(spv_rect_v0_10_vert, sizeof(spv_rect_v0_10_vert));
   VkShaderModule fm = shader(fs, fs_size);
   VkPipeline p = VK_NULL_HANDLE;
   if (vm && fm) {
      VkPipelineShaderStageCreateInfo st[2] = {
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
           .module = vm, .pName = "main" },
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
           .module = fm, .pName = "main" } };
      VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
      VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                    .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
      VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                               .viewportCount = 1, .scissorCount = 1 };
      VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
         .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE,
         .frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, .lineWidth = 1.0f };
      VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                  .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
      VkPipelineDepthStencilStateCreateInfo dss = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
         .depthTestEnable = dfmt != VK_FORMAT_UNDEFINED, .depthWriteEnable = dfmt != VK_FORMAT_UNDEFINED,
         .depthCompareOp = VK_COMPARE_OP_LESS, .maxDepthBounds = 1.0f };
      VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
      VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &ba };
      VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
      VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                              .dynamicStateCount = 2, .pDynamicStates = dyn };
      VkPipelineRenderingCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                           .colorAttachmentCount = 1, .pColorAttachmentFormats = &cfmt,
                                           .depthAttachmentFormat = dfmt };
      VkGraphicsPipelineCreateInfo gci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
         .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
         .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms,
         .pDepthStencilState = dfmt != VK_FORMAT_UNDEFINED ? &dss : NULL, .pColorBlendState = &cbs,
         .pDynamicState = &ds, .layout = layout };
      if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gci, NULL, &p) != VK_SUCCESS)
         p = VK_NULL_HANDLE;
   }
   if (vm) vkDestroyShaderModule(dev, vm, NULL);
   if (fm) vkDestroyShaderModule(dev, fm, NULL);
   return p;
}

typedef struct {
   VkImage img;
   VkDeviceMemory mem;
   VkImageView view;
   void *map;          /* LINEAR host-visible images only */
} kimg;

static int
img_create(kimg *k, uint32_t w, uint32_t h, VkFormat fmt, VkImageUsageFlags usage, VkImageAspectFlags aspect,
           int linear_host)
{
   memset(k, 0, sizeof(*k));
   VkImageCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D,
      .format = fmt, .extent = { w, h, 1 }, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
      .tiling = linear_host ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL, .usage = usage,
      .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
      .initialLayout = linear_host ? VK_IMAGE_LAYOUT_PREINITIALIZED : VK_IMAGE_LAYOUT_UNDEFINED };
   if (vkCreateImage(dev, &ici, NULL, &k->img) != VK_SUCCESS)
      return 0;
   VkMemoryRequirements mr;
   vkGetImageMemoryRequirements(dev, k->img, &mr);
   uint32_t t = linear_host ? find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                           VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
                            : find_mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
   if (t == UINT32_MAX)
      t = find_mem(mr.memoryTypeBits, 0);
   VkMemoryAllocateInfo mai = { .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = mr.size,
                                .memoryTypeIndex = t };
   if (vkAllocateMemory(dev, &mai, NULL, &k->mem) != VK_SUCCESS || vkBindImageMemory(dev, k->img, k->mem, 0) != VK_SUCCESS)
      return 0;
   if (linear_host && vkMapMemory(dev, k->mem, 0, VK_WHOLE_SIZE, 0, &k->map) != VK_SUCCESS)
      return 0;
   VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = k->img,
      .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt, .subresourceRange = { aspect, 0, 1, 0, 1 } };
   return vkCreateImageView(dev, &vci, NULL, &k->view) == VK_SUCCESS;
}

static void
img_destroy(kimg *k)
{
   if (k->view) vkDestroyImageView(dev, k->view, NULL);
   if (k->img) vkDestroyImage(dev, k->img, NULL);
   if (k->mem) vkFreeMemory(dev, k->mem, NULL);
   memset(k, 0, sizeof(*k));
}

/* records begin-rendering on colour (cleared to clear[]) and optional depth (cleared to 1.0) */
static void
begin_rect_pass(VkImageView cv, VkImageView dv, uint32_t W, uint32_t H, const float clear[4])
{
   VkRenderingAttachmentInfo ca = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = cv,
      .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_STORE };
   memcpy(ca.clearValue.color.float32, clear, 16);
   VkRenderingAttachmentInfo da = { .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = dv,
      .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
      .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE };
   da.clearValue.depthStencil.depth = 1.0f;
   VkRenderingInfo ri = { .sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = { { 0, 0 }, { W, H } },
                          .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &ca,
                          .pDepthAttachment = dv ? &da : NULL };
   vkCmdBeginRendering(cb, &ri);
   VkViewport vp = { 0, 0, (float)W, (float)H, 0, 1 };
   VkRect2D sc = { { 0, 0 }, { W, H } };
   vkCmdSetViewport(cb, 0, 1, &vp);
   vkCmdSetScissor(cb, 0, 1, &sc);
}

/* submit, wait, and decide whether the stage completed (readback no longer the 0x33 pattern) */
static int
stage_done(const char *name, const kbuf *rb, uint32_t npix, char *buf, size_t bufsz)
{
   uint64_t t0 = now_ms();
   VkResult w = cb_submit_wait(5000);
   uint32_t untouched = 0;
   const uint8_t *px = rb->p;
   for (uint32_t i = 0; i < npix; i++, px += 4)
      untouched += px[0] == 0x33 && px[1] == 0x33 && px[2] == 0x33 && px[3] == 0x33;
   snprintf(buf, bufsz, "(%d) %llu ms, %u of %u pixels untouched", (int)w, (unsigned long long)(now_ms() - t0),
            untouched, npix);
   if (w != VK_SUCCESS || untouched == npix) {
      expect(name, 0, buf);
      out("    %s did not complete - stopping the graphics tests here\n", name);
      g_gfx_dead = 1;
      return 0;
   }
   return 1;
}

static uint32_t
px_at(const kbuf *rb, uint32_t W, uint32_t x, uint32_t y)
{
   const uint8_t *p = (const uint8_t *)rb->p + ((size_t)y * W + x) * 4;
   return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void
test_depth_texture(void)
{
   char buf[320];
   const uint32_t W = 256, H = 256;
   const VkFormat cfmt = VK_FORMAT_R8G8B8A8_UNORM, dfmt = VK_FORMAT_D16_UNORM;
   kimg col, dep, tex, lin;
   kbuf rb, up;
   VkPipelineLayout pl_rect = VK_NULL_HANDLE, pl_tex = VK_NULL_HANDLE;
   VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
   VkDescriptorPool dp = VK_NULL_HANDLE;
   VkSampler smp = VK_NULL_HANDLE;
   VkPipeline p_depth = VK_NULL_HANDLE, p_tex = VK_NULL_HANDLE;
   VkBufferImageCopy bic = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
   const float black[4] = { 0, 0, 0, 1 };

   memset(&col, 0, sizeof(col)); memset(&dep, 0, sizeof(dep));
   memset(&tex, 0, sizeof(tex)); memset(&lin, 0, sizeof(lin));
   memset(&rb, 0, sizeof(rb)); memset(&up, 0, sizeof(up));
   out("-- graphics: depth + texture (vkcube's extra features)\n");
   if (g_gfx_dead) {
      expect("G4-G6", 0, "skipped: an earlier graphics stage did not complete");
      return;
   }
   VkFormatProperties fp;
   vkGetPhysicalDeviceFormatProperties(pd, dfmt, &fp);
   if (!expect("D16_UNORM depth attachment (optimal)",
               (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) != 0, ""))
      goto out;
   int ok = img_create(&col, W, H, cfmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT, 0) &&
            img_create(&dep, W, H, dfmt, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, 0) &&
            buf_create(&rb, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
   if (!expect("colour + depth images, readback buffer", ok, ""))
      goto out;
   VkPushConstantRange pr = { VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(rect_pc) };
   VkPipelineLayoutCreateInfo lci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
                                      .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
   if (!check("vkCreatePipelineLayout (rect)", vkCreatePipelineLayout(dev, &lci, NULL, &pl_rect)))
      goto out;
   p_depth = rect_pipeline(pl_rect, spv_solid_v0_10_frag, sizeof(spv_solid_v0_10_frag), cfmt, dfmt);
   if (!expect("pipeline with depth test (D16, LESS)", p_depth != VK_NULL_HANDLE, ""))
      goto out;

   /* ---- G4 depth */
   {
      rect_pc r[3] = {
         { { 1, 0, 0, 1 }, { -0.75f, -0.75f, 0.25f, 0.25f }, 0.5f, { 0 } },   /* red, z 0.5 */
         { { 0, 1, 0, 1 }, { -0.25f, -0.25f, 0.75f, 0.75f }, 0.7f, { 0 } },   /* green, z 0.7: behind red */
         { { 0, 0, 1, 1 }, { -0.10f, -0.10f, 0.10f, 0.10f }, 0.3f, { 0 } } }; /* blue, z 0.3: in front */
      memset(rb.p, 0x33, W * H * 4);
      cb_begin();
      barrier_img(col.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      {
         VkImageMemoryBarrier b = { .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = 0,
            .dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED, .newLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED, .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = dep.img, .subresourceRange = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1 } };
         vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                              VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                              0, 0, NULL, 0, NULL, 1, &b);
      }
      begin_rect_pass(col.view, dep.view, W, H, black);
      vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_depth);
      for (int i = 0; i < 3; i++) {
         vkCmdPushConstants(cb, pl_rect, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(r[i]), &r[i]);
         vkCmdDraw(cb, 6, 1, 0, 0);
      }
      vkCmdEndRendering(cb);
      barrier_img(col.img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, col.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bic);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      if (!stage_done("G4 depth test (D16)", &rb, W * H, buf, sizeof(buf)))
         goto out;
      /* NDC -> pixel: x = (ndc + 1) * 128.  Probe points: */
      uint32_t a = px_at(&rb, W, 40, 40);      /* red only (-0.69) */
      uint32_t o = px_at(&rb, W, 100, 100);    /* red over green (-0.22): red is nearer */
      uint32_t g = px_at(&rb, W, 200, 200);    /* green only (0.56) */
      uint32_t c = px_at(&rb, W, 128, 128);    /* blue in front of both */
      uint32_t k = px_at(&rb, W, 5, 250);      /* background */
      size_t l = strlen(buf);
      snprintf(buf + l, sizeof(buf) - l, "; red %08x overlap %08x green %08x centre %08x bg %08x", a, o, g, c, k);
      expect("G4 depth test (D16)", a == 0xff0000ff && o == 0xff0000ff && g == 0x00ff00ff && c == 0x0000ffff &&
                                    k == 0x000000ff, buf);
   }

   /* ---- textures: 8x8 checker, texel (x,y) = white if (x+y) odd else orange */
   {
      VkDescriptorSetLayoutBinding bd = { 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, NULL };
      VkDescriptorSetLayoutCreateInfo dlci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
                                               .bindingCount = 1, .pBindings = &bd };
      VkPipelineLayoutCreateInfo tlci = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, .setLayoutCount = 1,
                                          .pSetLayouts = &dsl, .pushConstantRangeCount = 1, .pPushConstantRanges = &pr };
      VkSamplerCreateInfo sci = { .sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO, .magFilter = VK_FILTER_NEAREST,
         .minFilter = VK_FILTER_NEAREST, .mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST,
         .addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
         .addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, .maxLod = 0.0f };
      VkDescriptorPoolSize ps = { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 };
      VkDescriptorPoolCreateInfo dpci = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, .maxSets = 2,
                                          .poolSizeCount = 1, .pPoolSizes = &ps };
      ok = vkCreateDescriptorSetLayout(dev, &dlci, NULL, &dsl) == VK_SUCCESS &&
           vkCreatePipelineLayout(dev, &tlci, NULL, &pl_tex) == VK_SUCCESS &&
           vkCreateSampler(dev, &sci, NULL, &smp) == VK_SUCCESS &&
           vkCreateDescriptorPool(dev, &dpci, NULL, &dp) == VK_SUCCESS;
      if (!expect("sampler, descriptor set layout, pool", ok, ""))
         goto out;
      p_tex = rect_pipeline(pl_tex, spv_tex_v0_10_frag, sizeof(spv_tex_v0_10_frag), cfmt, VK_FORMAT_UNDEFINED);
      if (!expect("pipeline sampling a texture", p_tex != VK_NULL_HANDLE, ""))
         goto out;
   }
   for (int pass = 0; pass < 2; pass++) {
      const char *name = pass ? "G6 LINEAR host-written texture" : "G5 optimal texture (CopyBufferToImage)";
      kimg *t = pass ? &lin : &tex;
      VkFormatProperties tfp;
      vkGetPhysicalDeviceFormatProperties(pd, cfmt, &tfp);
      if (pass && !(tfp.linearTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
         info(name, "skipped: RGBA8 LINEAR not sampleable");
         continue;
      }
      if (!expect(pass ? "LINEAR 8x8 texture (host visible)" : "optimal 8x8 texture",
                  img_create(t, 8, 8, cfmt, VK_IMAGE_USAGE_SAMPLED_BIT | (pass ? 0 : VK_IMAGE_USAGE_TRANSFER_DST_BIT),
                             VK_IMAGE_ASPECT_COLOR_BIT, pass), ""))
         goto out;
      uint32_t texel[64];
      for (uint32_t y = 0; y < 8; y++)
         for (uint32_t x = 0; x < 8; x++)
            texel[y * 8 + x] = ((x + y) & 1) ? 0xffffffffu : 0xff0080ffu;   /* bytes R,G,B,A = ff,80,00,ff */
      if (pass) {
         VkImageSubresource sr = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
         VkSubresourceLayout sl;
         vkGetImageSubresourceLayout(dev, t->img, &sr, &sl);
         for (uint32_t y = 0; y < 8; y++)
            memcpy((uint8_t *)t->map + sl.offset + y * sl.rowPitch, &texel[y * 8], 32);
      } else {
         if (!expect("upload buffer", buf_create(&up, sizeof(texel), VK_BUFFER_USAGE_TRANSFER_SRC_BIT), ""))
            goto out;
         memcpy(up.p, texel, sizeof(texel));
      }
      VkDescriptorSet set;
      VkDescriptorSetAllocateInfo dsai = { .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
                                           .descriptorPool = dp, .descriptorSetCount = 1, .pSetLayouts = &dsl };
      if (!check("vkAllocateDescriptorSets (texture)", vkAllocateDescriptorSets(dev, &dsai, &set)))
         goto out;
      VkDescriptorImageInfo dii = { smp, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
      VkWriteDescriptorSet wr = { .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, .dstSet = set, .dstBinding = 0,
                                  .descriptorCount = 1, .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                  .pImageInfo = &dii };
      vkUpdateDescriptorSets(dev, 1, &wr, 0, NULL);

      memset(rb.p, 0x33, W * H * 4);
      cb_begin();
      if (pass) {
         barrier_img(t->img, VK_IMAGE_LAYOUT_PREINITIALIZED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                     VK_ACCESS_SHADER_READ_BIT);
      } else {
         barrier_img(t->img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                     VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
         VkBufferImageCopy tc = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { 8, 8, 1 } };
         vkCmdCopyBufferToImage(cb, up.b, t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &tc);
         barrier_img(t->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                     VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
                     VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
      }
      barrier_img(col.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      begin_rect_pass(col.view, VK_NULL_HANDLE, W, H, black);
      vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p_tex);
      vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pl_tex, 0, 1, &set, 0, NULL);
      rect_pc full = { { 0, 0, 0, 0 }, { -1, -1, 1, 1 }, 0.5f, { 0 } };
      vkCmdPushConstants(cb, pl_tex, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(full), &full);
      vkCmdDraw(cb, 6, 1, 0, 0);
      vkCmdEndRendering(cb);
      barrier_img(col.img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, col.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bic);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      if (!stage_done(name, &rb, W * H, buf, sizeof(buf)))
         goto out;
      /* every 32x32 cell must be exactly its texel colour; sample cell centres */
      uint32_t bad = 0, first = 0;
      for (uint32_t cy = 0; cy < 8; cy++)
         for (uint32_t cx = 0; cx < 8; cx++) {
            uint32_t want = ((cx + cy) & 1) ? 0xffffffffu : 0xff8000ffu, got = px_at(&rb, W, cx * 32 + 16, cy * 32 + 16);
            if (got != want) {
               if (!bad) first = got;
               bad++;
            }
         }
      size_t l = strlen(buf);
      snprintf(buf + l, sizeof(buf) - l, "; %u of 64 cells wrong (first %08x), (16,16) %08x (48,16) %08x", bad,
               first, px_at(&rb, W, 16, 16), px_at(&rb, W, 48, 16));
      expect(name, bad == 0, buf);
      if (!pass)
         buf_destroy(&up);
   }

out:
   if (p_depth) vkDestroyPipeline(dev, p_depth, NULL);
   if (p_tex) vkDestroyPipeline(dev, p_tex, NULL);
   if (pl_rect) vkDestroyPipelineLayout(dev, pl_rect, NULL);
   if (pl_tex) vkDestroyPipelineLayout(dev, pl_tex, NULL);
   if (dp) vkDestroyDescriptorPool(dev, dp, NULL);
   if (dsl) vkDestroyDescriptorSetLayout(dev, dsl, NULL);
   if (smp) vkDestroySampler(dev, smp, NULL);
   img_destroy(&col); img_destroy(&dep); img_destroy(&tex); img_destroy(&lin);
   buf_destroy(&rb); buf_destroy(&up);
}

/* ------------------------------------------------------------------ 5. window */

/* ------------------------------------------------------------------ v0.16: many draws, much geometry */
#define G7_DRAWS 4096u
#define G7_INST  65536u
#define G8_SIDE  512u

typedef struct { float pos[3]; uint8_t col[4]; float uv[2]; uint32_t light[2]; } g7_vert;      /* 32 bytes */
typedef struct { int32_t x, y, n; float salt; } g7_inst;                                       /* 16 bytes */

static VkPipeline
multi_pipeline(VkPipelineLayout layout, const uint32_t *vs, size_t vs_size, VkFormat cfmt)
{
   VkShaderModule vm = shader(vs, vs_size), fm = shader(multi_frag, sizeof(multi_frag));
   VkPipeline p = VK_NULL_HANDLE;
   if (vm && fm) {
      VkPipelineShaderStageCreateInfo st[2] = {
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_VERTEX_BIT,
           .module = vm, .pName = "main" },
         { .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = VK_SHADER_STAGE_FRAGMENT_BIT,
           .module = fm, .pName = "main" } };
      VkVertexInputBindingDescription bd[2] = { { 0, sizeof(g7_vert), VK_VERTEX_INPUT_RATE_VERTEX },
                                                { 1, sizeof(g7_inst), VK_VERTEX_INPUT_RATE_INSTANCE } };
      VkVertexInputAttributeDescription ad[5] = {
         { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 1, 0, VK_FORMAT_R8G8B8A8_UNORM, 12 },
         { 2, 0, VK_FORMAT_R32G32_SFLOAT, 16 }, { 3, 1, VK_FORMAT_R32G32B32_SINT, 0 },
         { 4, 1, VK_FORMAT_R32_SFLOAT, 12 } };
      VkPipelineVertexInputStateCreateInfo vi = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
         .vertexBindingDescriptionCount = 2, .pVertexBindingDescriptions = bd,
         .vertexAttributeDescriptionCount = 5, .pVertexAttributeDescriptions = ad };
      VkPipelineInputAssemblyStateCreateInfo ia = { .sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                                                    .topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST };
      VkPipelineViewportStateCreateInfo vp = { .sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                                               .viewportCount = 1, .scissorCount = 1 };
      VkPipelineRasterizationStateCreateInfo rs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
         .polygonMode = VK_POLYGON_MODE_FILL, .cullMode = VK_CULL_MODE_NONE, .lineWidth = 1.0f };
      VkPipelineMultisampleStateCreateInfo ms = { .sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                                                  .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT };
      VkPipelineColorBlendAttachmentState ba = { .colorWriteMask = 0xF };
      VkPipelineColorBlendStateCreateInfo cbs = { .sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                                                  .attachmentCount = 1, .pAttachments = &ba };
      VkDynamicState dyn[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
      VkPipelineDynamicStateCreateInfo ds = { .sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                                              .dynamicStateCount = 2, .pDynamicStates = dyn };
      VkPipelineRenderingCreateInfo ri = { .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
                                           .colorAttachmentCount = 1, .pColorAttachmentFormats = &cfmt };
      VkGraphicsPipelineCreateInfo gci = { .sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &ri,
         .stageCount = 2, .pStages = st, .pVertexInputState = &vi, .pInputAssemblyState = &ia,
         .pViewportState = &vp, .pRasterizationState = &rs, .pMultisampleState = &ms, .pColorBlendState = &cbs,
         .pDynamicState = &ds, .layout = layout };
      if (vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gci, NULL, &p) != VK_SUCCESS)
         p = VK_NULL_HANDLE;
   }
   if (vm) vkDestroyShaderModule(dev, vm, NULL);
   if (fm) vkDestroyShaderModule(dev, fm, NULL);
   return p;
}

static uint32_t
g7_first(uint32_t i)       /* which instance draw i shows: every cell once, all 16 bits in use */
{
   return ((i * 1103u + 17u) & 4095u) | ((i * 7u & 15u) << 12);
}

static void
test_draws(void)
{
   char buf[320];
   const uint32_t W = 256, H = 256;
   const VkFormat cfmt = VK_FORMAT_R8G8B8A8_UNORM;
   const float black[4] = { 0, 0, 0, 1 };
   const uint32_t nv = 4 * 8 + (G8_SIDE + 1) * (G8_SIDE + 1), ni = 6 + 6 * G8_SIDE * G8_SIDE;
   VkBufferImageCopy bic = { 0, 0, 0, { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }, { 0, 0, 0 }, { W, H, 1 } };
   VkPipelineLayout pl = VK_NULL_HANDLE;
   VkPipeline p[2] = { VK_NULL_HANDLE, VK_NULL_HANDLE };
   VkPhysicalDeviceProperties pp;
   kimg col;
   kbuf rb, vb, ib, nb, db;

   memset(&col, 0, sizeof(col)); memset(&rb, 0, sizeof(rb)); memset(&vb, 0, sizeof(vb));
   memset(&ib, 0, sizeof(ib)); memset(&nb, 0, sizeof(nb)); memset(&db, 0, sizeof(db));
   out("-- graphics: many draws, much geometry (how Minecraft draws its terrain)\n");
   if (g_gfx_dead) {
      expect("G7-G8", 0, "skipped: an earlier graphics stage did not complete");
      return;
   }
   if (!have_multidraw) {
      info("G7-G8", "skipped: no multiDrawIndirect + drawIndirectFirstInstance");
      return;
   }
   vkGetPhysicalDeviceProperties(pd, &pp);
#ifndef KG_HOST_TEST
   {
      char v[16] = "";
      GetEnvironmentVariableA("KGDRM_INSTANCE", v, sizeof(v));
      snprintf(buf, sizeof(buf), "KGDRM_INSTANCE=%s", v[0] ? v : "(not set)");
      info("way of handing over firstInstance", buf);
   }
#endif
   int ok = img_create(&col, W, H, cfmt, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT, 0) &&
            buf_create(&rb, W * H * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT) &&
            buf_create(&vb, nv * sizeof(g7_vert), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
            buf_create(&ib, ni * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT) &&
            buf_create(&nb, G7_INST * sizeof(g7_inst), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) &&
            buf_create(&db, G7_DRAWS * sizeof(VkDrawIndexedIndirectCommand), VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
   VkPipelineLayoutCreateInfo plc = { .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
   ok = ok && vkCreatePipelineLayout(dev, &plc, NULL, &pl) == VK_SUCCESS;
   if (ok) {
      p[0] = multi_pipeline(pl, multi_vert, sizeof(multi_vert), cfmt);
      p[1] = multi_pipeline(pl, multi_inst_vert, sizeof(multi_inst_vert), cfmt);
   }
   if (!expect("image, buffers, 2 pipelines", ok && p[0] && p[1], ""))
      goto out;

   /* 8 copies of a quad (the draws use different base vertices), then the big grid */
   g7_vert *v = vb.p;
   for (uint32_t i = 0; i < 32; i++) {
      g7_vert t = { .pos = { (float)(i & 1), (float)(i >> 1 & 1), 0.5f }, .col = { 255, 255, 255, 255 } };
      v[i] = t;
   }
   for (uint32_t y = 0; y <= G8_SIDE; y++)
      for (uint32_t x = 0; x <= G8_SIDE; x++) {
         g7_vert t = { .pos = { x * 64.0f / G8_SIDE, y * 64.0f / G8_SIDE, 0.5f }, .col = { 255, 255, 255, 255 } };
         v[32 + y * (G8_SIDE + 1) + x] = t;
      }
   uint32_t *ix = ib.p;
   static const uint32_t quad[6] = { 0, 1, 2, 2, 1, 3 };
   memcpy(ix, quad, sizeof(quad));
   for (uint32_t y = 0, k = 6; y < G8_SIDE; y++)
      for (uint32_t x = 0; x < G8_SIDE; x++) {
         uint32_t a = y * (G8_SIDE + 1) + x, b = a + G8_SIDE + 1;
         ix[k++] = a; ix[k++] = a + 1; ix[k++] = b; ix[k++] = b; ix[k++] = a + 1; ix[k++] = b + 1;
      }
   g7_inst *in = nb.p;
   for (uint32_t i = 0; i < G7_INST; i++) {
      g7_inst t = { (int32_t)(i & 63), (int32_t)(i >> 6 & 63), (int32_t)(i & 4095), (float)((i >> 12) * 16 + 8) };
      in[i] = t;
   }
   VkDrawIndexedIndirectCommand *dc = db.p;
   for (uint32_t i = 0; i < G7_DRAWS; i++) {
      VkDrawIndexedIndirectCommand t = { 6, 1, 0, (int32_t)(i % 8 * 4), g7_first(i) };
      dc[i] = t;
   }

   for (int k = 0; k < 2; k++) {
      const char *what = k ? "G7b the same with gl_InstanceIndex" : "G7 4096 indirect draws, each its own instance";
      VkDeviceSize off[2] = { 0, 0 };
      VkBuffer bs[2] = { vb.b, nb.b };
      memset(rb.p, 0x33, W * H * 4);
      cb_begin();
      barrier_img(col.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      begin_rect_pass(col.view, VK_NULL_HANDLE, W, H, black);
      vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p[k]);
      vkCmdBindVertexBuffers(cb, 0, 2, bs, off);
      vkCmdBindIndexBuffer(cb, ib.b, 0, VK_INDEX_TYPE_UINT32);
      vkCmdDrawIndexedIndirect(cb, db.b, 0, G7_DRAWS, sizeof(VkDrawIndexedIndirectCommand));
      vkCmdEndRendering(cb);
      barrier_img(col.img, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyImageToBuffer(cb, col.img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rb.b, 1, &bic);
      barrier_mem(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                  VK_ACCESS_HOST_READ_BIT);
      if (!stage_done(what, &rb, W * H, buf, sizeof(buf)))
         goto out;
      uint32_t bad = 0, first = 0, got = 0, want = 0;
      for (uint32_t i = 0; i < G7_DRAWS; i++) {
         uint32_t n = g7_first(i), cell = n & 4095, x = (cell & 63) * 4, y = (cell >> 6) * 4;
         uint32_t w = (cell & 255) << 24 | (cell >> 8) << 16 | ((n >> 12) * 16 + 8) << 8 | 255;
         int wrong = 0;
         for (uint32_t c = 0; c < 16 && !wrong; c++) {
            uint32_t g = px_at(&rb, W, x + c % 4, y + c / 4);
            if (g != w) {
               wrong = 1;
               if (!bad) { first = i; got = g; want = w; }
            }
         }
         bad += (uint32_t)wrong;
      }
      size_t l = strlen(buf);
      if (bad)
         snprintf(buf + l, sizeof(buf) - l, "; %u of 4096 draws wrong, first: draw %u is %08x, not %08x", bad, first, got,
                  want);
      else
         snprintf(buf + l, sizeof(buf) - l, "; all 4096 cells right");
      expect(what, bad == 0, buf);
   }

   /* timing: 0 = 8 x 4096 draws, 1 = 4 x one draw with a quarter of a million quads */
   for (int k = 0; k < 2; k++) {
      double best = 1e9, best_rec = 1e9;
      VkDeviceSize off[2] = { 0, 0 };
      VkBuffer bs[2] = { vb.b, nb.b };
      VkResult w = VK_SUCCESS;
      for (int r = 0; r < 6 && w == VK_SUCCESS; r++) {
         double t0 = now_msf();
         cb_begin();
         barrier_img(col.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
         begin_rect_pass(col.view, VK_NULL_HANDLE, W, H, black);
         vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, p[0]);
         vkCmdBindVertexBuffers(cb, 0, 2, bs, off);
         vkCmdBindIndexBuffer(cb, ib.b, 0, VK_INDEX_TYPE_UINT32);
         if (k == 0)
            for (int i = 0; i < 8; i++)
               vkCmdDrawIndexedIndirect(cb, db.b, 0, G7_DRAWS, sizeof(VkDrawIndexedIndirectCommand));
         else
            for (int i = 0; i < 4; i++)
               vkCmdDrawIndexed(cb, ni - 6, 1, 6, 32, 0);
         vkCmdEndRendering(cb);
         double t1 = now_msf();
         w = cb_submit_wait(5000);
         double t2 = now_msf();
         if (t2 - t1 < best) best = t2 - t1;
         if (t1 - t0 < best_rec) best_rec = t1 - t0;
      }
      if (k == 0)
         snprintf(buf, sizeof(buf), "(%d) 32768 draws in %.2f ms = %.2f us per draw (recording %.2f ms)", (int)w, best,
                  best * 1e3 / 32768, best_rec);
      else
         snprintf(buf, sizeof(buf), "(%d) %.1f million vertices, %.1f million triangles in %.2f ms = %.0f million vertices/s",
                  (int)w, 4.0 * (G8_SIDE + 1) * (G8_SIDE + 1) / 1e6, 8.0 * G8_SIDE * G8_SIDE / 1e6, best,
                  4.0 * (G8_SIDE + 1) * (G8_SIDE + 1) / 1e3 / best);
      if (!expect(k ? "G8 speed: much geometry in few draws" : "G7 speed: many small draws", w == VK_SUCCESS, buf)) {
         g_gfx_dead = 1;
         break;
      }
   }
out:
   vkDeviceWaitIdle(dev);
   for (int k = 0; k < 2; k++)
      if (p[k]) vkDestroyPipeline(dev, p[k], NULL);
   if (pl) vkDestroyPipelineLayout(dev, pl, NULL);
   img_destroy(&col);
   buf_destroy(&rb); buf_destroy(&vb); buf_destroy(&ib); buf_destroy(&nb); buf_destroy(&db);
}

#ifndef KG_HOST_TEST
static volatile int g_quit;

static LRESULT CALLBACK
wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
   switch (m) {
   case WM_CLOSE:
   case WM_LBUTTONDOWN:
   case WM_KEYDOWN:
      g_quit = 1;
      return 0;
   case WM_PAINT:
      ValidateRect(h, NULL);
      return 0;
   default:
      return DefWindowProcA(h, m, w, l);
   }
}

static void
pump(void)
{
   MSG msg;
   while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageA(&msg);
   }
}

/* read the window's client area back through GDI; returns the centre pixel (0xRRGGBB) or -1 */
static long
capture_window(HWND hwnd, uint32_t w, uint32_t h)
{
   HDC wdc = GetDC(hwnd), mdc = CreateCompatibleDC(wdc);
   BITMAPINFO bi;
   void *bits = NULL;
   long c = -1;
   memset(&bi, 0, sizeof(bi));
   bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
   bi.bmiHeader.biWidth = (LONG)w;
   bi.bmiHeader.biHeight = -(LONG)h;
   bi.bmiHeader.biPlanes = 1;
   bi.bmiHeader.biBitCount = 32;
   HBITMAP bmp = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
   if (bmp && bits) {
      HGDIOBJ old = SelectObject(mdc, bmp);
      if (BitBlt(mdc, 0, 0, (int)w, (int)h, wdc, 0, 0, SRCCOPY)) {
         GdiFlush();
         const uint8_t *px = (const uint8_t *)bits + ((size_t)(h / 2) * w + w / 2) * 4;
         c = ((long)px[2] << 16) | ((long)px[1] << 8) | px[0];
         save_bmp("vktest_window_v0_16.bmp", bits, w, h, w * 4, 0);
      }
      SelectObject(mdc, old);
      DeleteObject(bmp);
   }
   DeleteDC(mdc);
   ReleaseDC(hwnd, wdc);
   return c;
}
#endif

static void
test_window(void)
{
   char buf[256];
   VkSurfaceKHR surf = VK_NULL_HANDLE;
   VkSwapchainKHR sc = VK_NULL_HANDLE;
   VkImage imgs[8];
   VkImageView views[8];
   VkSemaphore acq = VK_NULL_HANDLE, ren[8];
   VkPipeline p = VK_NULL_HANDLE;
   uint32_t nimg = 0, W = 720, H = 720;
   memset(views, 0, sizeof(views));
   memset(ren, 0, sizeof(ren));

   out("-- window (swapchain)\n");
   if (g_gfx_dead) {
      expect("window test", 0, "skipped: a graphics stage did not complete");
      return;
   }
   if (!expect("surface + swapchain extensions", have_surface_ext && have_swapchain_ext, ""))
      return;
#ifdef KG_HOST_TEST
   PFN_vkCreateHeadlessSurfaceEXT chs = (PFN_vkCreateHeadlessSurfaceEXT)gipa(inst, "vkCreateHeadlessSurfaceEXT");
   VkHeadlessSurfaceCreateInfoEXT hci = { .sType = VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
   if (!check("vkCreateHeadlessSurfaceEXT", chs ? chs(inst, &hci, NULL, &surf) : VK_ERROR_EXTENSION_NOT_PRESENT))
      return;
   const uint64_t run_ms = 2000;
#else
   HINSTANCE hi = GetModuleHandleA(NULL);
   WNDCLASSEXA wc = { sizeof(wc), CS_HREDRAW | CS_VREDRAW, wndproc, 0, 0, hi, NULL, LoadCursor(NULL, IDC_ARROW),
                      (HBRUSH)GetStockObject(BLACK_BRUSH), NULL, "pIMPvktest07", NULL };
   RegisterClassExA(&wc);
   RECT rc = { 0, 0, (LONG)W, (LONG)H };
   AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
   HWND hwnd = CreateWindowExA(0, "pIMPvktest07", "pIMP PanVK v0.10 - tap to close", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                               40, 40, rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, hi, NULL);
   if (!expect("CreateWindow 720x720", hwnd != NULL, ""))
      return;
   SetForegroundWindow(hwnd);
   pump();
   PFN_vkCreateWin32SurfaceKHR cws = (PFN_vkCreateWin32SurfaceKHR)gipa(inst, "vkCreateWin32SurfaceKHR");
   VkWin32SurfaceCreateInfoKHR wci = { .sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, .hinstance = hi,
                                       .hwnd = hwnd };
   if (!check("vkCreateWin32SurfaceKHR", cws ? cws(inst, &wci, NULL, &surf) : VK_ERROR_EXTENSION_NOT_PRESENT)) {
      DestroyWindow(hwnd);
      return;
   }
   const uint64_t run_ms = 10000;
#endif
   VkBool32 sup = VK_FALSE;
   vkGetPhysicalDeviceSurfaceSupportKHR(pd, 0, surf, &sup);
   if (!expect("vkGetPhysicalDeviceSurfaceSupportKHR", sup, ""))
      goto out;
   VkSurfaceCapabilitiesKHR caps;
   if (!check("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, surf, &caps)))
      goto out;
   if (caps.currentExtent.width != 0xFFFFFFFFu) {
      W = caps.currentExtent.width;
      H = caps.currentExtent.height;
   }
   uint32_t nf = 0;
   vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, NULL);
   VkSurfaceFormatKHR sf[32];
   if (nf > 32)
      nf = 32;
   vkGetPhysicalDeviceSurfaceFormatsKHR(pd, surf, &nf, sf);
   if (!expect("surface formats", nf > 0, ""))
      goto out;
   VkSurfaceFormatKHR fmt = sf[0];
   for (uint32_t i = 0; i < nf; i++)
      if (sf[i].format == VK_FORMAT_B8G8R8A8_UNORM) { fmt = sf[i]; break; }
   if (fmt.format != VK_FORMAT_B8G8R8A8_UNORM)
      for (uint32_t i = 0; i < nf; i++)
         if (sf[i].format == VK_FORMAT_R8G8B8A8_UNORM) { fmt = sf[i]; break; }
   uint32_t npm = 0;
   vkGetPhysicalDeviceSurfacePresentModesKHR(pd, surf, &npm, NULL);
   snprintf(buf, sizeof(buf), "%ux%u, images %u..%u, %u formats (using %d), %u present modes", W, H,
            caps.minImageCount, caps.maxImageCount, nf, (int)fmt.format, npm);
   info("surface", buf);
   if (!expect("surface extent", W > 0 && H > 0, ""))
      goto out;
   uint32_t want = caps.minImageCount < 2 ? 2 : caps.minImageCount;
   if (caps.maxImageCount && want > caps.maxImageCount)
      want = caps.maxImageCount;
   VkCompositeAlphaFlagBitsKHR ca = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
   if (!(caps.supportedCompositeAlpha & ca))
      for (uint32_t bit = 1; bit <= 8; bit <<= 1)
         if (caps.supportedCompositeAlpha & bit) { ca = (VkCompositeAlphaFlagBitsKHR)bit; break; }
   VkSwapchainCreateInfoKHR sci = { .sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR, .surface = surf,
      .minImageCount = want, .imageFormat = fmt.format, .imageColorSpace = fmt.colorSpace,
      .imageExtent = { W, H }, .imageArrayLayers = 1, .imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
      .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE, .preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR,
      .compositeAlpha = ca, .presentMode = VK_PRESENT_MODE_FIFO_KHR, .clipped = VK_TRUE };
   if (!(caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR))
      sci.preTransform = caps.currentTransform;
   if (!check("vkCreateSwapchainKHR", vkCreateSwapchainKHR(dev, &sci, NULL, &sc)))
      goto out;
   vkGetSwapchainImagesKHR(dev, sc, &nimg, NULL);
   if (nimg > 8)
      nimg = 8;
   vkGetSwapchainImagesKHR(dev, sc, &nimg, imgs);
   VkSemaphoreCreateInfo semci = { .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
   int ok = vkCreateSemaphore(dev, &semci, NULL, &acq) == VK_SUCCESS;
   for (uint32_t i = 0; i < nimg && ok; i++) {
      VkImageViewCreateInfo vci = { .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = imgs[i],
         .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = fmt.format,
         .subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 } };
      ok = vkCreateImageView(dev, &vci, NULL, &views[i]) == VK_SUCCESS &&
           vkCreateSemaphore(dev, &semci, NULL, &ren[i]) == VK_SUCCESS;
   }
   snprintf(buf, sizeof(buf), "%u images", nimg);
   if (!expect("swapchain images, views, semaphores", ok && nimg > 0, buf))
      goto out;
   p = tri_pipeline(fmt.format);
   if (!expect("pipeline for the swapchain format", p != VK_NULL_HANDLE, ""))
      goto out;

   const float clear[4] = { 0.10f, 0.10f, 0.12f, 1.0f };
   uint32_t frames = 0, fails = 0;
   VkResult last = VK_SUCCESS;
   uint64_t t0 = now_ms(), tmax = 0;
#ifndef KG_HOST_TEST
   long centre = -2;
   g_quit = 0;
#endif
   for (;;) {
      uint64_t tf = now_ms();
      if (tf - t0 >= run_ms)
         break;
#ifndef KG_HOST_TEST
      pump();
      if (g_quit)
         break;
#endif
      uint32_t idx;
      last = vkAcquireNextImageKHR(dev, sc, 2000000000ull, acq, VK_NULL_HANDLE, &idx);
      if (last != VK_SUCCESS && last != VK_SUBOPTIMAL_KHR) {
         fails++;
         break;
      }
      tri_pc pc = { { 0, 0, 0, 0 }, (float)((tf - t0) * 0.0015), (float)W / (float)H, 2, 0 };
      cb_begin();
      barrier_img(imgs[idx], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      tri_draw(views[idx], W, H, clear, &pc, p);
      barrier_img(imgs[idx], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                  VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0);
      vkEndCommandBuffer(cb);
      VkPipelineStageFlags ws = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
      VkSubmitInfo si = { .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .waitSemaphoreCount = 1, .pWaitSemaphores = &acq,
                          .pWaitDstStageMask = &ws, .commandBufferCount = 1, .pCommandBuffers = &cb,
                          .signalSemaphoreCount = 1, .pSignalSemaphores = &ren[idx] };
      vkResetFences(dev, 1, &fence);
      last = vkQueueSubmit(q, 1, &si, fence);
      if (last != VK_SUCCESS) {
         fails++;
         break;
      }
      VkPresentInfoKHR pi = { .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, .waitSemaphoreCount = 1,
                              .pWaitSemaphores = &ren[idx], .swapchainCount = 1, .pSwapchains = &sc,
                              .pImageIndices = &idx };
      last = vkQueuePresentKHR(q, &pi);
      if (last != VK_SUCCESS && last != VK_SUBOPTIMAL_KHR) {
         fails++;
         break;
      }
      /* one frame in flight: the command buffer and the acquire semaphore are reused next frame */
      last = vkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ull);
      if (last != VK_SUCCESS) {
         fails++;
         break;
      }
      frames++;
      uint64_t dt = now_ms() - tf;
      if (dt > tmax)
         tmax = dt;
#ifndef KG_HOST_TEST
      if (frames == 30)
         centre = capture_window(hwnd, W, H);
#endif
   }
   uint64_t el = now_ms() - t0;
   snprintf(buf, sizeof(buf), "%u frames in %llu ms = %.1f FPS, slowest frame %llu ms, last result %d", frames,
            (unsigned long long)el, el ? frames * 1000.0 / el : 0.0, (unsigned long long)tmax, (int)last);
   expect("acquire / render / present loop", fails == 0 && frames >= 10, buf);
#ifndef KG_HOST_TEST
   if (centre >= 0) {
      snprintf(buf, sizeof(buf), "centre pixel %06lx (clear colour is 1a1a1f; window image saved)", centre);
      info("window read back through GDI", buf);
   } else {
      info("window read back through GDI", centre == -2 ? "not reached (fewer than 30 frames)" : "BitBlt failed");
   }
#endif

out:
   if (dev)
      vkDeviceWaitIdle(dev);
   if (p) vkDestroyPipeline(dev, p, NULL);
   for (uint32_t i = 0; i < 8; i++) {
      if (views[i]) vkDestroyImageView(dev, views[i], NULL);
      if (ren[i]) vkDestroySemaphore(dev, ren[i], NULL);
   }
   if (acq) vkDestroySemaphore(dev, acq, NULL);
   if (sc) vkDestroySwapchainKHR(dev, sc, NULL);
   if (surf) vkDestroySurfaceKHR(inst, surf, NULL);
#ifndef KG_HOST_TEST
   DestroyWindow(hwnd);
   pump();
#endif
}

/* ------------------------------------------------------------------ main */
typedef VkResult (VKAPI_PTR *PFN_negotiate)(uint32_t *);

#ifndef KG_HOST_TEST
static HMODULE
load_icd(const char *arg, char *used, size_t usedsz)
{
   char cand[3][MAX_PATH];
   int n = 0;
   if (arg)
      snprintf(cand[n++], MAX_PATH, "%s", arg);
   snprintf(cand[n++], MAX_PATH, "%slibvulkan_panfrost.dll", g_dir);
   snprintf(cand[n++], MAX_PATH, "C:\\KlimtGpu\\vulkan\\libvulkan_panfrost.dll");
   for (int i = 0; i < n; i++) {
      HMODULE m = LoadLibraryExA(cand[i], NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
      out("  try %s: %s\n", cand[i], m ? "loaded" : "not loaded");
      if (m) {
         snprintf(used, usedsz, "%s", cand[i]);
         return m;
      }
   }
   return NULL;
}
#endif

int
main(int argc, char **argv)
{
   char buf[512];
   VkDebugUtilsMessengerEXT msgr = VK_NULL_HANDLE;
   int gfx_only = 0, draws_only = 0;
   const char *dll_arg = NULL;
   for (int i = 1; i < argc; i++) {
      if (!strcmp(argv[i], "--gfx-only"))
         gfx_only = 1;
      else if (!strcmp(argv[i], "--draws-only"))
         draws_only = 1;
      else
         dll_arg = argv[i];
   }
   (void)dll_arg;

#ifdef KG_HOST_TEST
   (void)argc; (void)argv;
   strcpy(g_dir, "./");
   g_log = fopen("vktest_host_v0_16.log", "w");
   out("vktest_panvk_v0_16 HOST TEST (libvulkan.so.1 + validation layer)\n");
   void *lib = dlopen("libvulkan.so.1", RTLD_NOW);
   gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : NULL;
   if (!expect("libvulkan.so.1", gipa != NULL, ""))
      goto done;
#else
   if (GetModuleFileNameA(NULL, g_dir, sizeof(g_dir)) > 0) {
      char *s = strrchr(g_dir, '\\');
      if (s) s[1] = 0;
   }
   snprintf(buf, sizeof(buf), "%svktest_panvk_v0_16%s.log", g_dir, gfx_only ? "_gfx" : draws_only ? "_draws" : "");
   g_log = fopen(buf, "w");
   out("vktest_panvk_v0_16 - PanVK on KlimtGpu (ICD loaded directly)%s\n", gfx_only ? "  [--gfx-only]" : draws_only ? "  [--draws-only]" : "");
   SetEnvironmentVariableA("PANVK_DEBUG", "startup");
   SetEnvironmentVariableA("MESA_LOG", "stderr");
   _putenv("PANVK_DEBUG=startup");
   _putenv("MESA_LOG=stderr");
   char dll[MAX_PATH] = "";
   HMODULE m = load_icd(dll_arg, dll, sizeof(dll));
   if (!expect("LoadLibrary(libvulkan_panfrost.dll)", m != NULL, m ? dll : "not found"))
      goto done;
   PFN_negotiate neg = (PFN_negotiate)(void *)GetProcAddress(m, "vk_icdNegotiateLoaderICDInterfaceVersion");
   gipa = (PFN_vkGetInstanceProcAddr)(void *)GetProcAddress(m, "vk_icdGetInstanceProcAddr");
   if (!expect("ICD entry points", neg && gipa, ""))
      goto done;
   uint32_t ver = 7;
   neg(&ver);
   snprintf(buf, sizeof(buf), "interface version %u", ver);
   expect("vk_icdNegotiateLoaderICDInterfaceVersion", ver >= 5, buf);
#endif

   /* ---- instance */
   PFN_vkCreateInstance vkCreateInstance = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
   PFN_vkEnumerateInstanceExtensionProperties eiep =
      (PFN_vkEnumerateInstanceExtensionProperties)gipa(NULL, "vkEnumerateInstanceExtensionProperties");
   const char *exts[4];
   uint32_t next = 0;
   int has_dbg = 0, has_surf = 0, has_plat = 0;
#ifdef KG_HOST_TEST
   const char *plat_ext = VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME;
#else
   const char *plat_ext = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#endif
   {
      uint32_t ne = 0;
      eiep(NULL, &ne, NULL);
      VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof(*ep));
      eiep(NULL, &ne, ep);
      for (uint32_t i = 0; i < ne; i++) {
         has_dbg |= !strcmp(ep[i].extensionName, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
         has_surf |= !strcmp(ep[i].extensionName, VK_KHR_SURFACE_EXTENSION_NAME);
         has_plat |= !strcmp(ep[i].extensionName, plat_ext);
      }
      free(ep);
   }
   if (has_dbg) exts[next++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
   if (has_surf && has_plat) {
      exts[next++] = VK_KHR_SURFACE_EXTENSION_NAME;
      exts[next++] = plat_ext;
      have_surface_ext = 1;
   }
   snprintf(buf, sizeof(buf), "debug_utils %d, surface %d, %s %d", has_dbg, has_surf, plat_ext, has_plat);
   info("instance extensions", buf);

   VkApplicationInfo ai = { .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .pApplicationName = "vktest_panvk_v0_16",
                            .apiVersion = VK_API_VERSION_1_3 };
   VkDebugUtilsMessengerCreateInfoEXT dci_msg = { .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT,
      .messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_INFO_BIT_EXT |
                         VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT,
      .messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                     VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT,
      .pfnUserCallback = dbg_cb };
   VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pNext = has_dbg ? &dci_msg : NULL,
                                .pApplicationInfo = &ai, .enabledExtensionCount = next, .ppEnabledExtensionNames = exts };
#ifdef KG_HOST_TEST
   const char *layers[] = { "VK_LAYER_KHRONOS_validation" };
   ici.enabledLayerCount = 1;
   ici.ppEnabledLayerNames = layers;
#endif
   if (!check("vkCreateInstance (API 1.3)", vkCreateInstance(&ici, NULL, &inst)))
      goto done;
#define LI(n) n = (PFN_##n)gipa(inst, #n);
   INST_FUNCS(LI)
   if (has_dbg) {
      PFN_vkCreateDebugUtilsMessengerEXT cm =
         (PFN_vkCreateDebugUtilsMessengerEXT)gipa(inst, "vkCreateDebugUtilsMessengerEXT");
      if (cm)
         check("vkCreateDebugUtilsMessengerEXT", cm(inst, &dci_msg, NULL, &msgr));
   }

   /* ---- physical device */
   uint32_t n = 0;
   vkEnumeratePhysicalDevices(inst, &n, NULL);
   snprintf(buf, sizeof(buf), "%u device(s)", n);
   if (!expect("vkEnumeratePhysicalDevices", n >= 1, buf))
      goto done_inst;
   n = 1;
   vkEnumeratePhysicalDevices(inst, &n, &pd);
   VkPhysicalDeviceProperties pp;
   vkGetPhysicalDeviceProperties(pd, &pp);
   out("  device: %s  API %u.%u.%u  driver 0x%08x  vendor 0x%04x id 0x%08x\n", pp.deviceName,
       VK_API_VERSION_MAJOR(pp.apiVersion), VK_API_VERSION_MINOR(pp.apiVersion),
       VK_API_VERSION_PATCH(pp.apiVersion), pp.driverVersion, pp.vendorID, pp.deviceID);
   vkGetPhysicalDeviceMemoryProperties(pd, &mp);
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      out("  memory type %u: flags 0x%x heap %u\n", i, mp.memoryTypes[i].propertyFlags, mp.memoryTypes[i].heapIndex);
   uint32_t qn = 0;
   vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, NULL);
   VkQueueFamilyProperties qf[8];
   if (qn > 8)
      qn = 8;
   vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf);
   for (uint32_t i = 0; i < qn; i++)
      out("  queue family %u: flags 0x%x count %u\n", i, qf[i].queueFlags, qf[i].queueCount);
   if (!expect("queue family 0 graphics + compute",
               qn > 0 && (qf[0].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) ==
                            (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT), ""))
      goto done_inst;
   VkPhysicalDeviceVulkan13Features f13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
   VkPhysicalDeviceFeatures2 f2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, .pNext = &f13 };
   vkGetPhysicalDeviceFeatures2(pd, &f2);
   if (!expect("dynamicRendering feature", f13.dynamicRendering, ""))
      goto done_inst;
   {
      uint32_t ne = 0;
      vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, NULL);
      VkExtensionProperties *ep = calloc(ne ? ne : 1, sizeof(*ep));
      vkEnumerateDeviceExtensionProperties(pd, NULL, &ne, ep);
      for (uint32_t i = 0; i < ne; i++)
         have_swapchain_ext |= !strcmp(ep[i].extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
      free(ep);
   }

   /* ---- device */
   VkPhysicalDeviceVulkan13Features e13 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES,
                                            .dynamicRendering = VK_TRUE };
   float prio = 1.0f;
   VkDeviceQueueCreateInfo qci = { .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueFamilyIndex = 0,
                                   .queueCount = 1, .pQueuePriorities = &prio };
   const char *dexts[] = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };
   VkPhysicalDeviceFeatures e10 = { .multiDrawIndirect = f2.features.multiDrawIndirect,
                                    .drawIndirectFirstInstance = f2.features.drawIndirectFirstInstance };
   have_multidraw = e10.multiDrawIndirect && e10.drawIndirectFirstInstance;
   VkDeviceCreateInfo dci = { .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &e13,
                              .queueCreateInfoCount = 1, .pQueueCreateInfos = &qci,
                              .enabledExtensionCount = (have_surface_ext && have_swapchain_ext) ? 1 : 0,
                              .ppEnabledExtensionNames = dexts, .pEnabledFeatures = &e10 };
   if (!check("vkCreateDevice (dynamicRendering, swapchain)", vkCreateDevice(pd, &dci, NULL, &dev)))
      goto done_inst;
#define LD(n) n = (PFN_##n)vkGetDeviceProcAddr(dev, #n);
   DEV_FUNCS(LD)
   vkGetDeviceQueue(dev, 0, 0, &q);
   VkCommandPoolCreateInfo cpi = { .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                   .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, .queueFamilyIndex = 0 };
   VkCommandBufferAllocateInfo cai = { .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                       .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY, .commandBufferCount = 1 };
   VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
   int ok = vkCreateCommandPool(dev, &cpi, NULL, &pool) == VK_SUCCESS;
   cai.commandPool = pool;
   ok = ok && vkAllocateCommandBuffers(dev, &cai, &cb) == VK_SUCCESS &&
        vkCreateFence(dev, &fci, NULL, &fence) == VK_SUCCESS;
   if (!expect("command pool, command buffer, fence", ok, ""))
      goto done_dev;

   if (draws_only) {
      test_draws();
   } else {
      if (!gfx_only) {
         test_transfer();
         test_compute();
      }
      test_offscreen();
      test_depth_texture();
      if (!gfx_only)
         test_window();
   }

   vkDeviceWaitIdle(dev);
   if (tri_layout) vkDestroyPipelineLayout(dev, tri_layout, NULL);
   vkDestroyFence(dev, fence, NULL);
   vkDestroyCommandPool(dev, pool, NULL);
done_dev:
   vkDestroyDevice(dev, NULL);
done_inst:
   if (msgr) {
      PFN_vkDestroyDebugUtilsMessengerEXT dm =
         (PFN_vkDestroyDebugUtilsMessengerEXT)gipa(inst, "vkDestroyDebugUtilsMessengerEXT");
      if (dm)
         dm(inst, msgr, NULL);
   }
   vkDestroyInstance(inst, NULL);
done:
#ifdef KG_HOST_TEST
   out("  validation messages: %d\n", g_val_msgs);
   if (g_val_msgs)
      g_fails++;
#endif
   out("\nRESULT: %s (%d failed)%s\n", g_fails ? "FAIL" : "PASS", g_fails,
       g_gfx_dead ? "  - a graphics stage did not complete (exit code 3)" : "");
   if (g_log)
      fclose(g_log);
   return g_gfx_dead ? 3 : g_fails ? 1 : 0;
}
