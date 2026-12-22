#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include "../common.h"
#include <vulkan/vulkan.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace embed = yurba::embed;

namespace
{
	// clang-format off: these lists never settle, two layouts alternate on every run
#define VK_FUNCS(X) \
	X(vkDestroyInstance) \
	X(vkEnumeratePhysicalDevices) \
	X(vkGetPhysicalDeviceProperties2) \
	X(vkGetPhysicalDeviceQueueFamilyProperties) \
	X(vkGetPhysicalDeviceMemoryProperties) \
	X(vkCreateDevice) \
	X(vkCreateWin32SurfaceKHR) \
	X(vkDestroySurfaceKHR) \
	X(vkGetPhysicalDeviceSurfaceSupportKHR) \
	X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
	X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
	X(vkGetDeviceProcAddr)

#define VK_DEVICE_FUNCS(X) \
	X(vkDestroyDevice) \
	X(vkGetDeviceQueue) \
	X(vkCreateSwapchainKHR) \
	X(vkDestroySwapchainKHR) \
	X(vkGetSwapchainImagesKHR) \
	X(vkAcquireNextImageKHR) \
	X(vkQueuePresentKHR) \
	X(vkQueueSubmit) \
	X(vkQueueWaitIdle) \
	X(vkDeviceWaitIdle) \
	X(vkCreateCommandPool) \
	X(vkDestroyCommandPool) \
	X(vkAllocateCommandBuffers) \
	X(vkResetCommandBuffer) \
	X(vkBeginCommandBuffer) \
	X(vkEndCommandBuffer) \
	X(vkCmdPipelineBarrier) \
	X(vkCmdBlitImage) \
	X(vkCmdClearColorImage) \
	X(vkCmdCopyImageToBuffer) \
	X(vkCreateSemaphore) \
	X(vkDestroySemaphore) \
	X(vkCreateImage) \
	X(vkDestroyImage) \
	X(vkGetImageMemoryRequirements) \
	X(vkAllocateMemory) \
	X(vkFreeMemory) \
	X(vkBindImageMemory) \
	X(vkCreateBuffer) \
	X(vkDestroyBuffer) \
	X(vkGetBufferMemoryRequirements) \
	X(vkBindBufferMemory) \
	X(vkMapMemory) \
	X(vkUnmapMemory) \
	X(vkGetMemoryWin32HandlePropertiesKHR) \
	X(vkImportSemaphoreWin32HandleKHR)
	// clang-format on

	PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
	PFN_vkCreateInstance vkCreateInstance = nullptr;

#define DECLARE(f) PFN_##f f = nullptr;
	VK_FUNCS(DECLARE)
	VK_DEVICE_FUNCS(DECLARE)
#undef DECLARE

	struct renderer
	{
			sample::host* h = nullptr;
			int pictures = 0;
			VkInstance instance = VK_NULL_HANDLE;
			VkPhysicalDevice gpu = VK_NULL_HANDLE;
			VkDevice device = VK_NULL_HANDLE;
			uint32_t family = 0;
			VkQueue queue = VK_NULL_HANDLE;
			VkSurfaceKHR surface = VK_NULL_HANDLE;
			VkSwapchainKHR swapchain = VK_NULL_HANDLE;
			VkFormat format = VK_FORMAT_B8G8R8A8_UNORM;
			std::vector<VkImage> images;
			VkCommandPool pool = VK_NULL_HANDLE;
			VkCommandBuffer cmd = VK_NULL_HANDLE;
			VkSemaphore acquired = VK_NULL_HANDLE;
			VkSemaphore rendered = VK_NULL_HANDLE;
			VkPhysicalDeviceMemoryProperties mem_props = {};
			uint64_t opened = 0;
			VkImage ui[2] = {};
			VkDeviceMemory ui_memory[2] = {};
			VkSemaphore ui_ready = VK_NULL_HANDLE;
			VkSemaphore ui_release = VK_NULL_HANDLE;
			VkBuffer readback = VK_NULL_HANDLE;
			VkDeviceMemory readback_mem = VK_NULL_HANDLE;

			int memory_type(uint32_t bits, VkMemoryPropertyFlags want)
			{
				for(uint32_t i = 0; i < mem_props.memoryTypeCount; i++)
					if((bits & (1u << i)) && (mem_props.memoryTypes[i].propertyFlags & want) == want) return (int) i;

				return -1;
			}

			bool init(sample::host& host)
			{
				h = &host;
				HMODULE lib = LoadLibraryW(L"vulkan-1.dll");
				if(!lib) return false;

				vkGetInstanceProcAddr = (PFN_vkGetInstanceProcAddr) GetProcAddress(lib, "vkGetInstanceProcAddr");
				vkCreateInstance = (PFN_vkCreateInstance) vkGetInstanceProcAddr(nullptr, "vkCreateInstance");

				VkApplicationInfo appi = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
				appi.pApplicationName = "yurba-embed-vulkan";
				appi.apiVersion = VK_API_VERSION_1_2; // timeline semaphores

				const char* inst_ext[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};

				VkInstanceCreateInfo ici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
				ici.pApplicationInfo = &appi;
				ici.enabledExtensionCount = 2;
				ici.ppEnabledExtensionNames = inst_ext;

				if(vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) return false;

#define LOAD(f) f = (PFN_##f) vkGetInstanceProcAddr(instance, #f);
				VK_FUNCS(LOAD)
#undef LOAD

				// the shared textures don't cross adapters
				uint64_t luid = embed::adapter_luid();

				uint32_t n = 0;
				vkEnumeratePhysicalDevices(instance, &n, nullptr);
				std::vector<VkPhysicalDevice> gpus(n);
				vkEnumeratePhysicalDevices(instance, &n, gpus.data());

				for(VkPhysicalDevice p : gpus)
				{
					VkPhysicalDeviceIDProperties id = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
					VkPhysicalDeviceProperties2 props = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id};
					vkGetPhysicalDeviceProperties2(p, &props);
					if(id.deviceLUIDValid && memcmp(id.deviceLUID, &luid, VK_LUID_SIZE) == 0) gpu = p;
				}

				if(!gpu)
				{
					printf("no Vulkan device on the view's adapter\n");
					return false;
				}

				vkGetPhysicalDeviceMemoryProperties(gpu, &mem_props);

				VkWin32SurfaceCreateInfoKHR sci = {VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
				sci.hinstance = GetModuleHandleW(nullptr);
				sci.hwnd = h->hwnd;

				if(vkCreateWin32SurfaceKHR(instance, &sci, nullptr, &surface) != VK_SUCCESS) return false;

				vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
				std::vector<VkQueueFamilyProperties> families(n);
				vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families.data());

				bool found = false;
				for(uint32_t i = 0; i < n && !found; i++)
				{
					VkBool32 present = VK_FALSE;
					vkGetPhysicalDeviceSurfaceSupportKHR(gpu, i, surface, &present);
					if((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present)
					{
						family = i;
						found = true;
					}
				}

				if(!found) return false;

				uint32_t nf = 0;
				vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &nf, nullptr);
				std::vector<VkSurfaceFormatKHR> formats(nf);
				vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &nf, formats.data());

				bool bgra = false;
				for(const VkSurfaceFormatKHR& f : formats)
					bgra |= f.format == VK_FORMAT_B8G8R8A8_UNORM;

				if(!bgra && nf) format = formats[0].format;

				float priority = 1.0f;
				VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
				qci.queueFamilyIndex = family;
				qci.queueCount = 1;
				qci.pQueuePriorities = &priority;

				const char* dev_ext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
				                         VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME};

				VkPhysicalDeviceVulkan12Features v12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
				v12.timelineSemaphore = VK_TRUE;

				VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &v12};
				dci.queueCreateInfoCount = 1;
				dci.pQueueCreateInfos = &qci;
				dci.enabledExtensionCount = 3;
				dci.ppEnabledExtensionNames = dev_ext;

				if(vkCreateDevice(gpu, &dci, nullptr, &device) != VK_SUCCESS) return false;

#define LOAD(f) f = (PFN_##f) vkGetDeviceProcAddr(device, #f);
				VK_DEVICE_FUNCS(LOAD)
#undef LOAD

				vkGetDeviceQueue(device, family, 0, &queue);

				if(!create_swapchain()) return false;

				VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
				pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
				pci.queueFamilyIndex = family;
				vkCreateCommandPool(device, &pci, nullptr, &pool);

				VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
				cai.commandPool = pool;
				cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
				cai.commandBufferCount = 1;
				vkAllocateCommandBuffers(device, &cai, &cmd);

				VkSemaphoreCreateInfo sem = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
				vkCreateSemaphore(device, &sem, nullptr, &acquired);
				vkCreateSemaphore(device, &sem, nullptr, &rendered);

				return true;
			}

			void destroy()
			{
				if(!device) return;

				vkDeviceWaitIdle(device);
				close_imported();

				if(readback) vkDestroyBuffer(device, readback, nullptr);
				if(readback_mem) vkFreeMemory(device, readback_mem, nullptr);

				vkDestroySemaphore(device, acquired, nullptr);
				vkDestroySemaphore(device, rendered, nullptr);
				vkDestroyCommandPool(device, pool, nullptr);
				vkDestroySwapchainKHR(device, swapchain, nullptr);
				vkDestroyDevice(device, nullptr);
				vkDestroySurfaceKHR(instance, surface, nullptr);
				vkDestroyInstance(instance, nullptr);

				device = VK_NULL_HANDLE;
			}

			bool create_swapchain()
			{
				VkSurfaceCapabilitiesKHR caps;
				vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);

				if(caps.currentExtent.width == 0 || caps.currentExtent.height == 0) return false;

				VkSwapchainKHR old = swapchain;

				VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
				ci.surface = surface;
				ci.minImageCount = std::max(2u, caps.minImageCount);
				ci.imageFormat = format;
				ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
				ci.imageExtent = caps.currentExtent;
				ci.imageArrayLayers = 1;
				ci.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
				ci.preTransform = caps.currentTransform;
				ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
				ci.presentMode = VK_PRESENT_MODE_FIFO_KHR;
				ci.clipped = VK_TRUE;
				ci.oldSwapchain = old;

				if(vkCreateSwapchainKHR(device, &ci, nullptr, &swapchain) != VK_SUCCESS) return false;

				if(old) vkDestroySwapchainKHR(device, old, nullptr);

				uint32_t n = 0;
				vkGetSwapchainImagesKHR(device, swapchain, &n, nullptr);
				images.resize(n);
				vkGetSwapchainImagesKHR(device, swapchain, &n, images.data());

				h->width = (int) caps.currentExtent.width;
				h->height = (int) caps.currentExtent.height;

				return true;
			}

			void close_imported()
			{
				for(int i = 0; i < 2; i++)
				{
					if(ui[i]) vkDestroyImage(device, ui[i], nullptr);
					if(ui_memory[i]) vkFreeMemory(device, ui_memory[i], nullptr);
					ui[i] = VK_NULL_HANDLE;
					ui_memory[i] = VK_NULL_HANDLE;
				}

				if(ui_ready) vkDestroySemaphore(device, ui_ready, nullptr);
				if(ui_release) vkDestroySemaphore(device, ui_release, nullptr);

				ui_ready = VK_NULL_HANDLE;
				ui_release = VK_NULL_HANDLE;
				opened = 0;
			}

			bool import_texture(void* handle, int w, int height, VkImage& image, VkDeviceMemory& memory)
			{
				VkExternalMemoryImageCreateInfo ext = {VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
				ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
				VkImageCreateInfo ci = {VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, &ext};
				ci.imageType = VK_IMAGE_TYPE_2D;
				ci.format = VK_FORMAT_B8G8R8A8_UNORM;
				ci.extent = {(uint32_t) w, (uint32_t) height, 1};
				ci.mipLevels = 1;
				ci.arrayLayers = 1;
				ci.samples = VK_SAMPLE_COUNT_1_BIT;
				ci.tiling = VK_IMAGE_TILING_OPTIMAL;
				ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
				ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

				if(vkCreateImage(device, &ci, nullptr, &image) != VK_SUCCESS) return false;

				VkMemoryWin32HandlePropertiesKHR hp = {VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
				if(vkGetMemoryWin32HandlePropertiesKHR(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT, (HANDLE) handle, &hp) !=
				   VK_SUCCESS)
					return false;

				VkMemoryRequirements req;
				vkGetImageMemoryRequirements(device, image, &req);

				int type = memory_type(req.memoryTypeBits & hp.memoryTypeBits, 0);

				if(type < 0) return false;

				VkMemoryDedicatedAllocateInfo dedicated = {VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
				dedicated.image = image;

				VkImportMemoryWin32HandleInfoKHR import = {VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR, &dedicated};
				import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
				import.handle = (HANDLE) handle; // Vulkan doesn't take ownership of a D3D11 texture handle

				VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, &import};
				ai.allocationSize = req.size;
				ai.memoryTypeIndex = (uint32_t) type;

				if(vkAllocateMemory(device, &ai, nullptr, &memory) != VK_SUCCESS) return false;

				return vkBindImageMemory(device, image, memory, 0) == VK_SUCCESS;
			}

			bool import_fence(void* handle, VkSemaphore& out)
			{
				VkSemaphoreTypeCreateInfo type = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
				type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
				VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &type};

				if(vkCreateSemaphore(device, &ci, nullptr, &out) != VK_SUCCESS) return false;

				VkImportSemaphoreWin32HandleInfoKHR import = {VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
				import.semaphore = out;
				import.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT; // also a D3D11 fence's handle
				import.handle = (HANDLE) handle;

				return vkImportSemaphoreWin32HandleKHR(device, &import) == VK_SUCCESS;
			}

			bool open(const embed::shared_frame& f)
			{
				close_imported();
				if(!import_texture(f.texture[0], f.width, f.height, ui[0], ui_memory[0]) ||
				   !import_texture(f.texture[1], f.width, f.height, ui[1], ui_memory[1]) || !import_fence(f.ready_fence, ui_ready) ||
				   !import_fence(f.release_fence, ui_release))
				{
					close_imported();
					return false;
				}

				opened = f.generation;
				return true;
			}

			static void barrier(VkCommandBuffer c, VkImage image, VkImageLayout from, VkImageLayout to,
			                    uint32_t src_family = VK_QUEUE_FAMILY_IGNORED, uint32_t dst_family = VK_QUEUE_FAMILY_IGNORED)
			{
				VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
				b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
				b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
				b.oldLayout = from;
				b.newLayout = to;
				b.srcQueueFamilyIndex = src_family;
				b.dstQueueFamilyIndex = dst_family;
				b.image = image;
				b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

				vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
				                     1, &b);
			}

			bool frame(bool read_back)
			{
				if(h->resized)
				{
					h->resized = false;
					vkDeviceWaitIdle(device);
					if(create_swapchain()) h->view->resize(h->width, h->height);
				}

				h->view->update();

				embed::shared_frame f;
				if(h->view->render_shared(f)) pictures++;

				if(f.generation && f.generation != opened)
				{
					vkDeviceWaitIdle(device); // nothing reads the old images any more
					if(!open(f)) return false;
				}

				uint32_t index = 0;
				VkResult r = vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);

				if(r == VK_ERROR_OUT_OF_DATE_KHR)
				{
					h->resized = true;
					return true;
				}

				VkImage target = images[index];
				bool draw = f.ready && opened == f.generation && f.width == h->width && f.height == h->height;

				vkResetCommandBuffer(cmd, 0);
				VkCommandBufferBeginInfo begin = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
				begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
				vkBeginCommandBuffer(cmd, &begin);

				barrier(cmd, target, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
				if(draw)
				{
					// acquire from the external queue family and release back
					VkImage src = ui[f.index];
					barrier(cmd, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_QUEUE_FAMILY_EXTERNAL, family);

					VkImageBlit blit = {};
					blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
					blit.srcOffsets[1] = {h->width, h->height, 1};
					blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
					blit.dstOffsets[1] = {h->width, h->height, 1};
					vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_GENERAL, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
					               VK_FILTER_NEAREST);

					barrier(cmd, src, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, family, VK_QUEUE_FAMILY_EXTERNAL);
				}
				else
				{
					VkClearColorValue black = {};
					VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
					vkCmdClearColorImage(cmd, target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
				}

				VkImageLayout layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
				if(read_back)
				{
					barrier(cmd, target, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
					layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
					copy_pixel(target);
				}

				barrier(cmd, target, layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
				vkEndCommandBuffer(cmd);

				// 1. the GPU waits until the view has finished that picture
				// 2. after the blit the view may draw into the other texture again
				VkSemaphore waits[] = {acquired, ui_ready};
				uint64_t wait_values[] = {0, f.ready};
				VkPipelineStageFlags stages[] = {VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT};
				VkSemaphore signals[] = {rendered, ui_release};
				uint64_t signal_values[] = {0, f.ready};
				uint32_t n = draw ? 2 : 1;

				VkTimelineSemaphoreSubmitInfo timeline = {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
				timeline.waitSemaphoreValueCount = n;
				timeline.pWaitSemaphoreValues = wait_values;
				timeline.signalSemaphoreValueCount = n;
				timeline.pSignalSemaphoreValues = signal_values;

				VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, &timeline};
				si.waitSemaphoreCount = n;
				si.pWaitSemaphores = waits;
				si.pWaitDstStageMask = stages;
				si.commandBufferCount = 1;
				si.pCommandBuffers = &cmd;
				si.signalSemaphoreCount = n;
				si.pSignalSemaphores = signals;

				if(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return false;

				VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
				pi.waitSemaphoreCount = 1;
				pi.pWaitSemaphores = &rendered;
				pi.swapchainCount = 1;
				pi.pSwapchains = &swapchain;
				pi.pImageIndices = &index;

				r = vkQueuePresentKHR(queue, &pi);
				if(r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) h->resized = true;

				vkQueueWaitIdle(queue); // one frame in flight keeps the sample simple
				return true;
			}

			void copy_pixel(VkImage image)
			{
				if(!readback)
				{
					VkBufferCreateInfo bi = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
					bi.size = 4;
					bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
					vkCreateBuffer(device, &bi, nullptr, &readback);

					VkMemoryRequirements req;
					vkGetBufferMemoryRequirements(device, readback, &req);

					VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
					ai.allocationSize = req.size;
					ai.memoryTypeIndex = (uint32_t) memory_type(req.memoryTypeBits,
					                                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

					vkAllocateMemory(device, &ai, nullptr, &readback_mem);
					vkBindBufferMemory(device, readback, readback_mem, 0);
				}

				VkBufferImageCopy region = {};
				region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
				region.imageOffset = {sample::kProbeX, sample::kProbeY, 0};
				region.imageExtent = {1, 1, 1};
				vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
			}

			uint32_t read_pixel()
			{
				void* p = nullptr;
				uint32_t v = 0;
				if(vkMapMemory(device, readback_mem, 0, 4, 0, &p) == VK_SUCCESS)
				{
					v = *(uint32_t*) p;
					vkUnmapMemory(device, readback_mem);
				}

				return v;
			}
	};
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmd, int)
{
	embed::settings s;
	if(!embed::initialize(s))
	{
		printf("embed::initialize failed\n");
		return 2;
	}

	sample::host host;
	renderer r;
	if(!host.create(L"YurbaEmbed - Vulkan", "Vulkan", cmd) || !r.init(host))
	{
		printf("the window or the Vulkan device failed\n");
		return 2;
	}

	return sample::run(host, r, "vulkan");
}
