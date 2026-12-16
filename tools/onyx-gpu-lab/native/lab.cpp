#define VK_USE_PLATFORM_ANDROID_KHR
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <dlfcn.h>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

// Each isolated Android worker owns one session. Resources stay alive until
// PixelCopy completes and the worker exits; no GPU handles cross processes.
#define CHECK(x) do { VkResult r=(x); if(r!=VK_SUCCESS) throw std::runtime_error(std::string(#x)+":"+std::to_string(r)); } while(0)
#define LOAD_I(n) auto n=reinterpret_cast<PFN_##n>(get(instance,#n)); if(!n) throw std::runtime_error("missing " #n)
#define LOAD_D(n) auto n=reinterpret_cast<PFN_##n>(getd(device,#n)); if(!n) throw std::runtime_error("missing " #n)
struct Buffer { VkBuffer b=VK_NULL_HANDLE; VkDeviceMemory m=VK_NULL_HANDLE; void* map=nullptr; };
static void pattern(uint8_t* p,uint32_t w,uint32_t h,bool bgra) {
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
        unsigned q=(x>=w/2)+(y>=h/2)*2;
        uint8_t r=(q==0||q==3)?255:0,g=(q==1||q==3)?255:0,b=(q==2||q==3)?255:0;
        *p++=bgra?b:r;*p++=g;*p++=bgra?r:b;*p++=255;
    }
}
extern "C" JNIEXPORT jstring JNICALL
Java_com_libertyrecomp_MainActivity_00024Worker_nativeRun(JNIEnv* env,jclass,jobject surface) {
    const char* stage="loader";
    bool offscreen=false,present=false;
    int mismatch=-1;
    uint32_t width=0,height=0,format=0,transform=0;
    double offscreenMs=0;
    auto report=[&](const std::string& error) {
        // Escape diagnostic strings so even driver errors are valid JSON.
        std::string safe;
        for(char c:error) {if(c=='"'||c=='\\')safe+='\\';if(static_cast<unsigned char>(c)>=32)safe+=c;}
        std::string s="{\"stage\":\""+std::string(stage)+"\",\"error\":\""+safe+"\",\"offscreen_pass\":"+(offscreen?"true":"false")+
            ",\"offscreen_mismatched_bytes\":"+std::to_string(mismatch)+",\"offscreen_submit_wait_cpu_ms\":"+std::to_string(offscreenMs)+
            ",\"present_submitted\":"+(present?"true":"false")+",\"width\":"+std::to_string(width)+",\"height\":"+std::to_string(height)+
            ",\"format\":"+std::to_string(format)+",\"surface_transform\":"+std::to_string(transform)+"}";
        return env->NewStringUTF(s.c_str());
    };
    try {
        void* loader=dlopen("libvulkan.so",RTLD_NOW|RTLD_LOCAL|RTLD_NOLOAD);
        if(!loader)throw std::runtime_error("proxy not loaded");
        auto get=reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader,"vkGetInstanceProcAddr"));
        auto getd=reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(loader,"vkGetDeviceProcAddr"));
        if(!get||!getd)throw std::runtime_error("missing proxy dispatch");
        VkInstance instance=VK_NULL_HANDLE;
        LOAD_I(vkCreateInstance);
        const char* ie[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
        VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        ai.pApplicationName="Onyx GPU Lab";ai.apiVersion=VK_API_VERSION_1_2;
        VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ci.pApplicationInfo=&ai;ci.enabledExtensionCount=2;ci.ppEnabledExtensionNames=ie;
        stage="instance";CHECK(vkCreateInstance(&ci,nullptr,&instance));
        LOAD_I(vkEnumeratePhysicalDevices);LOAD_I(vkGetPhysicalDeviceQueueFamilyProperties);
        LOAD_I(vkGetPhysicalDeviceSurfaceSupportKHR);LOAD_I(vkGetPhysicalDeviceSurfaceFormatsKHR);
        LOAD_I(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);LOAD_I(vkCreateAndroidSurfaceKHR);
        LOAD_I(vkGetPhysicalDeviceMemoryProperties);LOAD_I(vkCreateDevice);
        ANativeWindow* win=ANativeWindow_fromSurface(env,surface);
        if(!win)throw std::runtime_error("no Android window");
        VkAndroidSurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};sci.window=win;
        VkSurfaceKHR surf=VK_NULL_HANDLE;stage="surface";CHECK(vkCreateAndroidSurfaceKHR(instance,&sci,nullptr,&surf));
        uint32_t n=0;CHECK(vkEnumeratePhysicalDevices(instance,&n,nullptr));
        if(!n)throw std::runtime_error("no physical device");
        std::vector<VkPhysicalDevice> devs(n);CHECK(vkEnumeratePhysicalDevices(instance,&n,devs.data()));
        VkPhysicalDevice pd=devs[0];uint32_t qn=0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd,&qn,nullptr);
        std::vector<VkQueueFamilyProperties> qp(qn);vkGetPhysicalDeviceQueueFamilyProperties(pd,&qn,qp.data());
        uint32_t family=UINT32_MAX;
        for(uint32_t j=0;j<qn;j++){VkBool32 ok=VK_FALSE;CHECK(vkGetPhysicalDeviceSurfaceSupportKHR(pd,j,surf,&ok));if(ok&&qp[j].queueCount&&(qp[j].queueFlags&VK_QUEUE_GRAPHICS_BIT)){family=j;break;}}
        if(family==UINT32_MAX)throw std::runtime_error("no graphics+present queue");
        uint32_t fn=0;CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(pd,surf,&fn,nullptr));
        std::vector<VkSurfaceFormatKHR> fm(fn);CHECK(vkGetPhysicalDeviceSurfaceFormatsKHR(pd,surf,&fn,fm.data()));
        VkSurfaceFormatKHR sf{};bool found=false;
        for(auto f:fm)if(f.format==VK_FORMAT_R8G8B8A8_UNORM||f.format==VK_FORMAT_B8G8R8A8_UNORM||f.format==VK_FORMAT_R8G8B8A8_SRGB||f.format==VK_FORMAT_B8G8R8A8_SRGB){sf=f;found=true;break;}
        if(!found&&fm.size()==1&&fm[0].format==VK_FORMAT_UNDEFINED){sf=fm[0];sf.format=VK_FORMAT_R8G8B8A8_UNORM;found=true;}
        if(!found)throw std::runtime_error("no supported RGBA8 surface format");
        format=sf.format;
        bool bgra=sf.format==VK_FORMAT_B8G8R8A8_UNORM||sf.format==VK_FORMAT_B8G8R8A8_SRGB;
        float priority=1;VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qi.queueFamilyIndex=family;qi.queueCount=1;qi.pQueuePriorities=&priority;
        const char* de[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME};VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};di.queueCreateInfoCount=1;di.pQueueCreateInfos=&qi;di.enabledExtensionCount=1;di.ppEnabledExtensionNames=de;
        VkDevice device=VK_NULL_HANDLE;stage="device";CHECK(vkCreateDevice(pd,&di,nullptr,&device));
        LOAD_D(vkGetDeviceQueue);LOAD_D(vkCreateCommandPool);LOAD_D(vkAllocateCommandBuffers);
        LOAD_D(vkBeginCommandBuffer);LOAD_D(vkEndCommandBuffer);LOAD_D(vkCmdPipelineBarrier);
        LOAD_D(vkCreateBuffer);LOAD_D(vkGetBufferMemoryRequirements);LOAD_D(vkAllocateMemory);
        LOAD_D(vkBindBufferMemory);LOAD_D(vkMapMemory);LOAD_D(vkCreateImage);LOAD_D(vkGetImageMemoryRequirements);
        LOAD_D(vkBindImageMemory);LOAD_D(vkCmdCopyBufferToImage);LOAD_D(vkCmdCopyImageToBuffer);
        LOAD_D(vkCreateFence);LOAD_D(vkQueueSubmit);LOAD_D(vkWaitForFences);
        LOAD_D(vkCreateSwapchainKHR);LOAD_D(vkGetSwapchainImagesKHR);LOAD_D(vkAcquireNextImageKHR);
        LOAD_D(vkCreateSemaphore);LOAD_D(vkQueuePresentKHR);
        VkQueue queue;vkGetDeviceQueue(device,family,0,&queue);
        VkPhysicalDeviceMemoryProperties mp{};vkGetPhysicalDeviceMemoryProperties(pd,&mp);
        auto memoryType=[&](uint32_t bits,VkMemoryPropertyFlags flags){
            for(uint32_t i=0;i<mp.memoryTypeCount;i++)if((bits&(1u<<i))&&(mp.memoryTypes[i].propertyFlags&flags)==flags)return i;
            throw std::runtime_error("required memory type unavailable");
        };
        auto buffer=[&](VkDeviceSize size) {
            Buffer b;VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=size;bi.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;bi.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
            CHECK(vkCreateBuffer(device,&bi,nullptr,&b.b));
            VkMemoryRequirements req{};vkGetBufferMemoryRequirements(device,b.b,&req);
            VkMemoryAllocateInfo mi{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};mi.allocationSize=req.size;mi.memoryTypeIndex=memoryType(req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            CHECK(vkAllocateMemory(device,&mi,nullptr,&b.m));CHECK(vkBindBufferMemory(device,b.b,b.m,0));CHECK(vkMapMemory(device,b.m,0,size,0,&b.map));return b;
        };
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};pi.queueFamilyIndex=family;VkCommandPool pool;CHECK(vkCreateCommandPool(device,&pi,nullptr,&pool));
        auto command=[&](){VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};ca.commandPool=pool;ca.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;ca.commandBufferCount=1;VkCommandBuffer cmd;CHECK(vkAllocateCommandBuffers(device,&ca,&cmd));VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;CHECK(vkBeginCommandBuffer(cmd,&begin));return cmd;};
        auto transition=[&](VkCommandBuffer cmd,VkImage img,VkImageLayout old,VkImageLayout next,VkAccessFlags src,VkAccessFlags dst,VkPipelineStageFlags from,VkPipelineStageFlags to){
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};b.oldLayout=old;b.newLayout=next;b.srcAccessMask=src;b.dstAccessMask=dst;b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;b.image=img;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};vkCmdPipelineBarrier(cmd,from,to,0,0,nullptr,0,nullptr,1,&b);
        };
        auto region=[](uint32_t w,uint32_t h,VkDeviceSize offset){VkBufferImageCopy c{};c.bufferOffset=offset;c.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};c.imageExtent={w,h,1};return c;};
        stage="offscreen_roundtrip";
        constexpr uint32_t side=128;constexpr VkDeviceSize size=side*side*4;
        Buffer buf=buffer(size*2);pattern(static_cast<uint8_t*>(buf.map),side,side,bgra);memset(static_cast<uint8_t*>(buf.map)+size,0,size);
        VkImageCreateInfo im{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};im.imageType=VK_IMAGE_TYPE_2D;im.format=sf.format;im.extent={side,side,1};im.mipLevels=1;im.arrayLayers=1;im.samples=VK_SAMPLE_COUNT_1_BIT;im.tiling=VK_IMAGE_TILING_OPTIMAL;im.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;im.sharingMode=VK_SHARING_MODE_EXCLUSIVE;im.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        VkImage image;CHECK(vkCreateImage(device,&im,nullptr,&image));VkMemoryRequirements ir{};vkGetImageMemoryRequirements(device,image,&ir);VkMemoryAllocateInfo ia{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};ia.allocationSize=ir.size;ia.memoryTypeIndex=memoryType(ir.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);VkDeviceMemory mem;CHECK(vkAllocateMemory(device,&ia,nullptr,&mem));CHECK(vkBindImageMemory(device,image,mem,0));
        VkCommandBuffer cmd=command();
        transition(cmd,image,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        auto upload=region(side,side,0);vkCmdCopyBufferToImage(cmd,buf.b,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&upload);
        transition(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        auto download=region(side,side,size);vkCmdCopyImageToBuffer(cmd,image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,buf.b,1,&download);
        VkBufferMemoryBarrier bb{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};bb.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;bb.dstAccessMask=VK_ACCESS_HOST_READ_BIT;bb.srcQueueFamilyIndex=bb.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;bb.buffer=buf.b;bb.offset=size;bb.size=size;vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,nullptr,1,&bb,0,nullptr);
        CHECK(vkEndCommandBuffer(cmd));VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};VkFence fence;CHECK(vkCreateFence(device,&fi,nullptr,&fence));
        VkSubmitInfo sub{VK_STRUCTURE_TYPE_SUBMIT_INFO};sub.commandBufferCount=1;sub.pCommandBuffers=&cmd;
        auto t0=std::chrono::steady_clock::now();CHECK(vkQueueSubmit(queue,1,&sub,fence));CHECK(vkWaitForFences(device,1,&fence,VK_TRUE,8000000000ull));
        offscreenMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t0).count();
        mismatch=0;auto bytes=static_cast<uint8_t*>(buf.map);for(VkDeviceSize j=0;j<size;j++)if(bytes[j]!=bytes[size+j])mismatch++;offscreen=mismatch==0;
        stage="swapchain";VkSurfaceCapabilitiesKHR caps{};CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd,surf,&caps));
        if(!(caps.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_DST_BIT))throw std::runtime_error("surface transfer dst unsupported; display test not run");
        VkExtent2D extent=caps.currentExtent;
        if(extent.width==UINT32_MAX){extent.width=std::clamp(static_cast<uint32_t>(ANativeWindow_getWidth(win)),caps.minImageExtent.width,caps.maxImageExtent.width);extent.height=std::clamp(static_cast<uint32_t>(ANativeWindow_getHeight(win)),caps.minImageExtent.height,caps.maxImageExtent.height);}
        width=extent.width;height=extent.height;if(!width||!height||uint64_t(width)*height>20000000)throw std::runtime_error("invalid extent");
        VkSwapchainCreateInfoKHR sw{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};sw.surface=surf;sw.minImageCount=caps.minImageCount+1;if(caps.maxImageCount)sw.minImageCount=std::min(sw.minImageCount,caps.maxImageCount);sw.imageFormat=sf.format;sw.imageColorSpace=sf.colorSpace;sw.imageExtent=extent;sw.imageArrayLayers=1;sw.imageUsage=VK_IMAGE_USAGE_TRANSFER_DST_BIT;sw.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE;sw.preTransform=(caps.supportedTransforms&VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)?VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR:caps.currentTransform;transform=sw.preTransform;
        sw.compositeAlpha=static_cast<VkCompositeAlphaFlagBitsKHR>(caps.supportedCompositeAlpha&(~caps.supportedCompositeAlpha+1u));sw.presentMode=VK_PRESENT_MODE_FIFO_KHR;sw.clipped=VK_TRUE;
        VkSwapchainKHR chain;CHECK(vkCreateSwapchainKHR(device,&sw,nullptr,&chain));uint32_t count=0;CHECK(vkGetSwapchainImagesKHR(device,chain,&count,nullptr));std::vector<VkImage> imgs(count);CHECK(vkGetSwapchainImagesKHR(device,chain,&count,imgs.data()));
        Buffer screen=buffer(VkDeviceSize(width)*height*4);pattern(static_cast<uint8_t*>(screen.map),width,height,bgra);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};VkSemaphore acquire,complete;CHECK(vkCreateSemaphore(device,&si,nullptr,&acquire));CHECK(vkCreateSemaphore(device,&si,nullptr,&complete));
        stage="acquire";uint32_t idx=0;VkResult ar=vkAcquireNextImageKHR(device,chain,5000000000ull,acquire,VK_NULL_HANDLE,&idx);if(ar!=VK_SUCCESS&&ar!=VK_SUBOPTIMAL_KHR)throw std::runtime_error("acquire:"+std::to_string(ar));
        stage="present";cmd=command();transition(cmd,imgs[idx],VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        auto copy=region(width,height,0);vkCmdCopyBufferToImage(cmd,screen.b,imgs[idx],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
        transition(cmd,imgs[idx],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_ACCESS_TRANSFER_WRITE_BIT,0,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);CHECK(vkEndCommandBuffer(cmd));
        VkPipelineStageFlags wait=VK_PIPELINE_STAGE_TRANSFER_BIT;sub.waitSemaphoreCount=1;sub.pWaitSemaphores=&acquire;sub.pWaitDstStageMask=&wait;sub.signalSemaphoreCount=1;sub.pSignalSemaphores=&complete;sub.pCommandBuffers=&cmd;CHECK(vkQueueSubmit(queue,1,&sub,VK_NULL_HANDLE));
        VkPresentInfoKHR pres{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};pres.waitSemaphoreCount=1;pres.pWaitSemaphores=&complete;pres.swapchainCount=1;pres.pSwapchains=&chain;pres.pImageIndices=&idx;VkResult pr=vkQueuePresentKHR(queue,&pres);if(pr!=VK_SUCCESS&&pr!=VK_SUBOPTIMAL_KHR)throw std::runtime_error("present:"+std::to_string(pr));present=true;stage="done";return report("");
    }catch(const std::exception& e){return report(e.what());}
}
