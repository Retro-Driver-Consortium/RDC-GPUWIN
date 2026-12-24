/*
 * GWVKTST.EXE - Vulkan through GPUWIN: loads Mesa's Vulkan driver
 * (vulkan_radeon.dll, or the DLL named on the command line) as an ICD,
 * without a Vulkan loader, makes an instance and a device, prints what the
 * GPU offers, and fills a buffer on the GPU (CP DMA on the graphics queue,
 * then the transfer queue's engine when there is one). Output to the
 * console, the debugger and C:\GWVKTST.LOG; as GWVKOFF.EXE it powers the
 * machine off when done.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>

static FILE *logf;
static int passed, failed;

static HANDLE com = INVALID_HANDLE_VALUE;

static void print(const char *f, ...)
{
	char b[1024];
	va_list ap;

	va_start(ap, f);
	vsnprintf(b, sizeof(b), f, ap);
	va_end(ap);
	fputs(b, stdout);
	if (logf) {
		fputs(b, logf);
		fflush(logf);
	}
	OutputDebugStringA(b);
	if (com != INVALID_HANDLE_VALUE) {      /* COM1: a test machine's serial log */
		DWORD n;

		WriteFile(com, b, (DWORD)strlen(b), &n, NULL);
	}
}

static void check(int ok, const char *what)
{
	ok ? passed++ : failed++;
	print("%s %s\n", ok ? "ok  " : "FAIL", what);
}

static void poweroff(void)
{
	HANDLE tok;
	TOKEN_PRIVILEGES tp;

	if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
		LookupPrivilegeValueA(NULL, "SeShutdownPrivilege", &tp.Privileges[0].Luid);
		tp.PrivilegeCount = 1;
		tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
		AdjustTokenPrivileges(tok, FALSE, &tp, 0, NULL, NULL);
		CloseHandle(tok);
	}
	ExitWindowsEx(EWX_POWEROFF | EWX_FORCE, 0);
}

/* the entry points the test uses, from the ICD */
static PFN_vkGetInstanceProcAddr gipa;
static PFN_vkGetDeviceProcAddr gdpa;
#define VKI(inst, name) PFN_##name p##name = (PFN_##name)gipa(inst, #name)
#define VKD(dev, name) PFN_##name p##name = (PFN_##name)gdpa(dev, #name)

static uint32_t find_memory(const VkPhysicalDeviceMemoryProperties *mp, uint32_t bits, VkMemoryPropertyFlags want)
{
	uint32_t i;

	for (i = 0; i < mp->memoryTypeCount; i++)
		if ((bits & (1u << i)) && (mp->memoryTypes[i].propertyFlags & want) == want)
			return i;
	return ~0u;
}

/* vkCmdFillBuffer of 256 bytes on the queue family's first queue, read back */
static void fill_test(VkInstance inst, VkPhysicalDevice pd, VkDevice dev, uint32_t family, const char *name)
{
	VKI(inst, vkGetPhysicalDeviceMemoryProperties);
	VKD(dev, vkGetDeviceQueue);
	VKD(dev, vkCreateBuffer);
	VKD(dev, vkGetBufferMemoryRequirements);
	VKD(dev, vkAllocateMemory);
	VKD(dev, vkBindBufferMemory);
	VKD(dev, vkMapMemory);
	VKD(dev, vkCreateCommandPool);
	VKD(dev, vkAllocateCommandBuffers);
	VKD(dev, vkBeginCommandBuffer);
	VKD(dev, vkCmdFillBuffer);
	VKD(dev, vkEndCommandBuffer);
	VKD(dev, vkCreateFence);
	VKD(dev, vkQueueSubmit);
	VKD(dev, vkWaitForFences);
	VKD(dev, vkDestroyFence);
	VKD(dev, vkDestroyCommandPool);
	VKD(dev, vkDestroyBuffer);
	VKD(dev, vkFreeMemory);
	VkPhysicalDeviceMemoryProperties mp;
	VkBufferCreateInfo bci = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	VkCommandPoolCreateInfo cpi = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
	VkCommandBufferAllocateInfo cbai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
	VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
	VkMemoryRequirements mr;
	VkQueue q;
	VkBuffer buf;
	VkDeviceMemory mem;
	VkCommandPool pool;
	VkCommandBuffer cb;
	VkFence fence;
	volatile uint32_t *p = NULL;
	VkResult r;
	char what[128];
	int i, good;

	pvkGetPhysicalDeviceMemoryProperties(pd, &mp);
	pvkGetDeviceQueue(dev, family, 0, &q);
	bci.size = 256;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
	if (pvkCreateBuffer(dev, &bci, NULL, &buf) != VK_SUCCESS) {
		check(0, "vkCreateBuffer");
		return;
	}
	pvkGetBufferMemoryRequirements(dev, buf, &mr);
	mai.allocationSize = mr.size;
	mai.memoryTypeIndex = find_memory(&mp, mr.memoryTypeBits,
					  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	if (mai.memoryTypeIndex == ~0u || pvkAllocateMemory(dev, &mai, NULL, &mem) != VK_SUCCESS) {
		check(0, "host-visible memory");
		pvkDestroyBuffer(dev, buf, NULL);
		return;
	}
	pvkBindBufferMemory(dev, buf, mem, 0);
	pvkMapMemory(dev, mem, 0, VK_WHOLE_SIZE, 0, (void **)&p);
	for (i = 0; p && i < 64; i++)
		p[i] = 0;
	cpi.queueFamilyIndex = family;
	pvkCreateCommandPool(dev, &cpi, NULL, &pool);
	cbai.commandPool = pool;
	cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cbai.commandBufferCount = 1;
	pvkAllocateCommandBuffers(dev, &cbai, &cb);
	cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	pvkBeginCommandBuffer(cb, &cbbi);
	pvkCmdFillBuffer(cb, buf, 0, 256, 0x600d1dea);
	pvkEndCommandBuffer(cb);
	pvkCreateFence(dev, &fci, NULL, &fence);
	si.commandBufferCount = 1;
	si.pCommandBuffers = &cb;
	r = pvkQueueSubmit(q, 1, &si, fence);
	snprintf(what, sizeof(what), "vkQueueSubmit (%s queue)", name);
	check(r == VK_SUCCESS, what);
	r = pvkWaitForFences(dev, 1, &fence, VK_TRUE, 2000000000ull);
	snprintf(what, sizeof(what), "fence signalled (%s queue): %d", name, (int)r);
	check(r == VK_SUCCESS, what);
	good = p != NULL;
	for (i = 0; p && i < 64; i++)
		good &= p[i] == 0x600d1dea;
	print("buffer after the fill: %08x %08x ... %08x\n", p ? p[0] : 0, p ? p[1] : 0, p ? p[63] : 0);
	snprintf(what, sizeof(what), "vkCmdFillBuffer on the GPU (%s queue)", name);
	check(good, what);
	pvkDestroyFence(dev, fence, NULL);
	pvkDestroyCommandPool(dev, pool, NULL);
	pvkDestroyBuffer(dev, buf, NULL);
	pvkFreeMemory(dev, mem, NULL);
}

int main(int argc, char **argv)
{
	const char *dll = argc > 1 ? argv[1] : "vulkan_radeon.dll";
	PFN_vkGetInstanceProcAddr icd_gipa;
	VkResult (VKAPI_PTR *negotiate)(uint32_t *);
	VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
	VkInstanceCreateInfo ici = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
	VkDeviceQueueCreateInfo qci[2];
	VkDeviceCreateInfo dci = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
	VkQueueFamilyProperties qf[16];
	VkPhysicalDevice pds[8];
	VkPhysicalDeviceProperties props;
	VkInstance inst = VK_NULL_HANDLE;
	VkDevice dev = VK_NULL_HANDLE;
	uint32_t n = 8, nqf = 16, i, gfx = ~0u, xfer = ~0u, ver = 2;
	float prio = 1.0f;
	char me[MAX_PATH];
	HMODULE m;
	VkResult r;

	logf = fopen("C:\\GWVKTST.LOG", "w");
	com = CreateFileA("COM1", GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
	m = LoadLibraryA(dll);
	print("%s: %s (error %lu)\n", dll, m ? "loaded" : "not loaded", m ? 0ul : GetLastError());
	check(m != NULL, "the Vulkan driver loads");
	if (!m)
		goto out;
	icd_gipa = (PFN_vkGetInstanceProcAddr)GetProcAddress(m, "vk_icdGetInstanceProcAddr");
	negotiate = (void *)GetProcAddress(m, "vk_icdNegotiateLoaderICDInterfaceVersion");
	if (negotiate)
		negotiate(&ver);
	check(icd_gipa != NULL, "vk_icdGetInstanceProcAddr");
	if (!icd_gipa)
		goto out;
	gipa = icd_gipa;
	{
		VKI(NULL, vkCreateInstance);

		app.pApplicationName = "GWVKTST";
		app.apiVersion = VK_API_VERSION_1_3;
		ici.pApplicationInfo = &app;
		r = pvkCreateInstance(&ici, NULL, &inst);
		print("vkCreateInstance: %d\n", (int)r);
		check(r == VK_SUCCESS, "vkCreateInstance");
		if (r != VK_SUCCESS)
			goto out;
	}
	{
		VKI(inst, vkEnumeratePhysicalDevices);
		VKI(inst, vkGetPhysicalDeviceProperties);
		VKI(inst, vkGetPhysicalDeviceQueueFamilyProperties);
		VKI(inst, vkCreateDevice);

		r = pvkEnumeratePhysicalDevices(inst, &n, pds);
		print("physical devices: %u (%d)\n", r == VK_SUCCESS || r == VK_INCOMPLETE ? n : 0, (int)r);
		check((r == VK_SUCCESS || r == VK_INCOMPLETE) && n > 0, "a physical device");
		if (!(r == VK_SUCCESS || r == VK_INCOMPLETE) || !n)
			goto out;
		pvkGetPhysicalDeviceProperties(pds[0], &props);
		print("deviceName: %s\n", props.deviceName);
		print("apiVersion: %u.%u.%u, driverVersion %08x, vendor %04x, device %04x, type %d\n",
		      VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
		      VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion, props.vendorID, props.deviceID,
		      (int)props.deviceType);
		check(props.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU, "the device is the GPU");
		pvkGetPhysicalDeviceQueueFamilyProperties(pds[0], &nqf, qf);
		for (i = 0; i < nqf; i++) {
			print("queue family %u: flags %x, %u queue(s)\n", i, qf[i].queueFlags, qf[i].queueCount);
			if (gfx == ~0u && (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT))
				gfx = i;
			else if (xfer == ~0u && !(qf[i].queueFlags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT)) &&
				 (qf[i].queueFlags & VK_QUEUE_TRANSFER_BIT))
				xfer = i;
		}
		check(gfx != ~0u, "a graphics queue");
		if (gfx == ~0u)
			goto out;
		memset(qci, 0, sizeof(qci));
		qci[0].sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		qci[0].queueFamilyIndex = gfx;
		qci[0].queueCount = 1;
		qci[0].pQueuePriorities = &prio;
		qci[1] = qci[0];
		qci[1].queueFamilyIndex = xfer;
		dci.queueCreateInfoCount = xfer != ~0u ? 2 : 1;
		dci.pQueueCreateInfos = qci;
		r = pvkCreateDevice(pds[0], &dci, NULL, &dev);
		print("vkCreateDevice: %d\n", (int)r);
		check(r == VK_SUCCESS, "vkCreateDevice");
		if (r != VK_SUCCESS)
			goto out;
		gdpa = (PFN_vkGetDeviceProcAddr)gipa(inst, "vkGetDeviceProcAddr");
		fill_test(inst, pds[0], dev, gfx, "graphics");
		if (xfer != ~0u)
			fill_test(inst, pds[0], dev, xfer, "transfer");
		{
			VKD(dev, vkDestroyDevice);

			pvkDestroyDevice(dev, NULL);
		}
	}
	{
		VKI(inst, vkDestroyInstance);

		pvkDestroyInstance(inst, NULL);
	}
out:
	print("RESULT pass=%d fail=%d\n", passed, failed);
	if (logf)
		fclose(logf);
	GetModuleFileNameA(NULL, me, sizeof(me));
	if (strstr(me, "GWVKOFF"))
		poweroff();
	return failed != 0;
}
