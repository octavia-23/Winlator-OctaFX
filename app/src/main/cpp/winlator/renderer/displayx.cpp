#include <sys/socket.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/un.h>
#include <string.h>
#include <thread>
#include <mutex>

#include <android/api-level.h>
#include <android/log.h>
#include <android/hardware_buffer.h>
#include <android/surface_control.h>
#include <android/native_window_jni.h>
#include <android/native_window.h>

#include "displayx.hpp"

#define LOG_TAG "DisplayX"
#define printf(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)

using PFNASURFACETRANSACTIONSETPOSITION = void (*)(ASurfaceTransaction*, ASurfaceControl*, int32_t, int32_t);
using PFNASURFACETRANSACTIONSETBUFFER = void (*)(ASurfaceTransaction*, ASurfaceControl*, AHardwareBuffer*, int);
using PFNASURFACETRANSACTIONSETGEOMETRY = void (*)(ASurfaceTransaction*, ASurfaceControl*, const ARect&, const ARect&, int32_t);
using PFNASURFACETRANSACTIONSETZORDER = void (*)(ASurfaceTransaction*, ASurfaceControl*, int32_t);
using PFNASURFACETRANSACTIONSETVISIBILITY = void (*)(ASurfaceTransaction*, ASurfaceControl*, enum ASurfaceTransactionVisibility);
using PFNASURFACETRANSACTIONSETBUFFERTRANSPARENCY = void (*)(ASurfaceTransaction*, ASurfaceControl*, enum ASurfaceTransactionTransparency);
using PFNASURFACETRANSACTIONSETBUFFERALPHA = void (*)(ASurfaceTransaction*, ASurfaceControl*, float);
using PFNASURFACETRANSACTIONSTATSGETPRESENTFENCEFD = int (*)(ASurfaceTransactionStats*);
using PFNASURFACETRANSACTIONREPARENT = void (*)(ASurfaceTransaction*, ASurfaceControl*, ASurfaceControl*);
using PFNASURFACETRANSACTIONSETONCOMPLETE = void (*)(ASurfaceTransaction*, void*, ASurfaceTransaction_OnComplete);
using PFNASURFACETRANSACTIONSETONCOMMIT = void (*)(ASurfaceTransaction*, void*, ASurfaceTransaction_OnCommit);
using PFNASURFACETRANSACTIONSETENABLEBACKPRESSURE = void (*)(ASurfaceTransaction*, ASurfaceControl*, bool);
using PFNASURFACETRANSACTIONSETFRAMETIMELINE = void (*)(ASurfaceTransaction*, AVsyncId);
using PFNASURFACETRANSACTIONSETFRAMERATE = void (*)(ASurfaceTransaction*, ASurfaceControl*, float, int8_t);
using PFNASURFACETRANSACTIONSETFRAMERATEWITHCHANGESTRATEGY = void (*)(ASurfaceTransaction*, ASurfaceControl*, float, int8_t, int8_t);
using PFNASURFACETRANSACTIONCREATE = ASurfaceTransaction* (*)();
using PFNASURFACETRANSACTIONDELETE = void (*)(ASurfaceTransaction*);
using PFNASURFACETRANSACTIONAPPLY = void (*)(ASurfaceTransaction*);

using PFNASURFACECONTROLACQUIRE = void (*)(ASurfaceControl*);
using PFNASURFACECONTROLRELEASE = void (*)(ASurfaceControl*);
using PFNASURFACECONTROLCREATE = ASurfaceControl* (*)(ASurfaceControl*, const char*);
using PFNASURFACECONTROLCREATEFROMWINDOW = ASurfaceControl* (*)(ANativeWindow*, const char*);

using PFNACHOREOGRAPHERGETINSTANCE = AChoreographer* (*)();
using PFNACHOREOGRAPHERPOSTFRAMECALLBACK64 = void (*)(AChoreographer*, AChoreographer_frameCallback64, void*);
using PFNACHOREOGRAPHERPOSTVSYNCCALLBACK = void (*)(AChoreographer*, AChoreographer_vsyncCallback, void*);
using PFNACHOREOGRAPHERGETFRAMETIMELINEVSYNCID = AVsyncId (*)(const AChoreographerFrameCallbackData*, size_t);
using PFNACHOREOGRAPHERGETPREFERREDTIMELINEINDEX = size_t (*)(const AChoreographerFrameCallbackData*);


using PFNAPERFORMANCEHINTGETMANAGER = APerformanceHintManager* (*)();
using PFNAPERFORMANCEHINTCREATESESSION = APerformanceHintSession* (*)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
using PFNAPERFORMANCEHINTREPORTACTUALWORKDURATION = int (*)(APerformanceHintSession*, int64_t);
using PFNAPERFORMANCEHINTUPDATETARGETWORKDURATION = int (*)(APerformanceHintSession*, int64_t);
using PFNAPERFORMANCEHINTCLOSESESSION = void (*)(APerformanceHintSession*);

static PFNASURFACETRANSACTIONSETPOSITION pfnASurfaceTransactionSetPosition = nullptr;
static PFNASURFACETRANSACTIONSETBUFFER pfnASurfaceTransactionSetBuffer = nullptr;
static PFNASURFACETRANSACTIONSETGEOMETRY pfnASurfaceTransactionSetGeometry = nullptr;
static PFNASURFACETRANSACTIONSETZORDER pfnASurfaceTransactionSetZOrder = nullptr;
static PFNASURFACETRANSACTIONSETVISIBILITY pfnASurfaceTransactionSetVisibility = nullptr;
static PFNASURFACETRANSACTIONSETBUFFERALPHA pfnASurfaceTransactionSetBufferAlpha = nullptr;
static PFNASURFACETRANSACTIONSETBUFFERTRANSPARENCY pfnASurfaceTransactionSetBufferTransparency = nullptr;
static PFNASURFACETRANSACTIONREPARENT pfnASurfaceTransactionReparent = nullptr;
static PFNASURFACETRANSACTIONSETONCOMPLETE pfnASurfaceTransactionSetOnComplete = nullptr;
static PFNASURFACETRANSACTIONSETONCOMMIT pfnASurfaceTransactionSetOnCommit = nullptr;
static PFNASURFACETRANSACTIONSETENABLEBACKPRESSURE pfnASurfaceTransactionSetEnableBackPressure = nullptr;
static PFNASURFACETRANSACTIONSTATSGETPRESENTFENCEFD pfnASurfaceTransactionStatsGetPresentFenceFd = nullptr;
static PFNASURFACETRANSACTIONSETFRAMETIMELINE pfnASurfaceTransactionSetFrameTimeline = nullptr;
static PFNASURFACETRANSACTIONSETFRAMERATE pfnASurfaceTransactionSetFrameRate = nullptr;
static PFNASURFACETRANSACTIONSETFRAMERATEWITHCHANGESTRATEGY pfnASurfaceTransactionSetFrameRateWithChangeStrategy = nullptr;
static PFNASURFACETRANSACTIONCREATE pfnASurfaceTransactionCreate = nullptr;
static PFNASURFACETRANSACTIONDELETE pfnASurfaceTransactionDelete = nullptr;
static PFNASURFACETRANSACTIONAPPLY pfnASurfaceTransactionApply = nullptr;

static PFNASURFACECONTROLACQUIRE pfnASurfaceControlAcquire = nullptr;
static PFNASURFACECONTROLRELEASE pfnASurfaceControlRelease = nullptr;
static PFNASURFACECONTROLCREATE pfnASurfaceControlCreate = nullptr;
static PFNASURFACECONTROLCREATEFROMWINDOW pfnASurfaceControlCreateFromWindow = nullptr;

static PFNACHOREOGRAPHERGETINSTANCE pfnAChoreographerGetInstance = nullptr;
static PFNACHOREOGRAPHERPOSTFRAMECALLBACK64 pfnAChoreographerPostFrameCallback64 = nullptr;
static PFNACHOREOGRAPHERPOSTVSYNCCALLBACK pfnAChoreographerPostVsyncCallback = nullptr;
static PFNACHOREOGRAPHERGETFRAMETIMELINEVSYNCID pfnAChoreographerGetFrameTimelineVsyncId = nullptr;
static PFNACHOREOGRAPHERGETPREFERREDTIMELINEINDEX pfnAChoreographerGetPreferredTimelineIndex = nullptr;

static PFNAPERFORMANCEHINTGETMANAGER pfnAPerformanceHintGetManager = nullptr;
static PFNAPERFORMANCEHINTCREATESESSION pfnAPerformanceHintCreateSession = nullptr;
static PFNAPERFORMANCEHINTREPORTACTUALWORKDURATION pfnAPerformanceHintReportActualWorkDuration = nullptr;
static PFNAPERFORMANCEHINTUPDATETARGETWORKDURATION pfnAPerformanceHintUpdateTargetWorkDuration = nullptr;
static PFNAPERFORMANCEHINTCLOSESESSION pfnAPerformanceHintCloseSession = nullptr;

void DisplayX::onFrameCallback64(int64_t frameTimeNanos, void* data) {
    auto *self = reinterpret_cast<DisplayX *>(data);
   
    if (self->cursorUpdate && self->cursorManager->control && !self->paused) {
        self->eventLock.notify();
    }
    
    {
        auto lock = self->presentLock.lock();
        if (!self->presentRequests.empty() && self->presentRR) {
            self->requestUpdate = true;
            self->presentLock.notify();
        }
    }
    
    pfnAChoreographerPostFrameCallback64(self->choreographer, DisplayX::onFrameCallback64, self);
}

void DisplayX::onVsyncCallback(const AChoreographerFrameCallbackData* callbackData, void* data) {
    auto *self = reinterpret_cast<DisplayX *>(data);
   
    if (self->cursorUpdate && self->cursorManager->control && !self->paused) {
        self->eventLock.notify();
    }
    
    size_t index = pfnAChoreographerGetPreferredTimelineIndex(callbackData);
    AVsyncId id = pfnAChoreographerGetFrameTimelineVsyncId(callbackData, index);
    
    {
        auto lock = self->presentLock.lock();
        self->vsyncId = id;
        if (!self->presentRequests.empty() && self->presentRR) {
            self->requestUpdate = true;
            self->presentLock.notify();
        }
    }
    
    pfnAChoreographerPostVsyncCallback(self->choreographer, DisplayX::onVsyncCallback, self);
}

static void sendFD(int& socket, int fd) {
    std::vector<char> control_buffer(CMSG_SPACE(sizeof(int)));

    char dummy = 0;
    struct iovec iov{};
    iov.iov_len = 1;
    iov.iov_base = &dummy;

    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control_buffer.data();
    msg.msg_controllen = control_buffer.size();
                                                                                                             struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    cmsg->cmsg_level = SOL_SOCKET;
    cmsg->cmsg_type = SCM_RIGHTS;
    cmsg->cmsg_len = CMSG_LEN(sizeof(int));
    
    *reinterpret_cast<int*>(CMSG_DATA(cmsg)) = fd;

    sendmsg(socket, &msg, 0);
}

static int readFD(int& socket) {
    std::vector<char> msg_contents(1);
    struct iovec iov{};
    iov.iov_base = msg_contents.data();
    iov.iov_len = msg_contents.size();
            
    std::vector<char> control_buf(CMSG_SPACE(sizeof(int)));
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = control_buf.data();
    msg.msg_controllen = control_buf.size();
            
    recvmsg(socket, &msg, MSG_WAITALL);
            
    struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
    int fd = *reinterpret_cast<int*>(CMSG_DATA(cmsg));
            
    return fd;
}

void DisplayX::networkThreadLoop() {
    static constexpr int ADD_CLIENT_SWAPCHAIN = 1;
    static constexpr int PRESENT_IMAGE = 2;
    static constexpr int DESTROY_CLIENT_SWAPCHAIN = 3;
    
    std::array<struct epoll_event, 2> events;
    int n;
    int res;
    int efd;
    int server_fd;
    std::unordered_map<uint8_t, std::unique_ptr<DisplayXSwapchain>> clientSwapchains;
    
    server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) 
        printf("Failed to create native rendering socket");
                
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    memcpy(addr.sun_path + 1, "displayx", strlen("displayx"));
    addr.sun_path[0] = '\0';
    socklen_t len = offsetof(struct sockaddr_un, sun_path) + 1 + strlen("displayx");
    res = bind(server_fd, (struct sockaddr *)&addr, len);
    if (res < 0)
        printf("Failed to bind native rendering socket");
               
    res = listen(server_fd, 1);
    if (res < 0)
        printf("Failed to listent to native rendering socket");
                
    efd = epoll_create1(0);
    struct epoll_event event{};
    event.data.fd = server_fd;
    event.events = EPOLLIN;
            
    epoll_ctl(efd, EPOLL_CTL_ADD, server_fd, &event);

    JNIEnv *env = cache->getEnv();
           
    while ((n = epoll_wait(efd, events.data(), 2, -1))) {
        if (stopped) {
            printf("Stopping networkThread");
            close(server_fd);
            clientSwapchains.erase(clientSwapchains.begin(), clientSwapchains.end());
            return;
        }
        
        for (int i = 0; i < n; i++) {
            if (events[i].data.fd == server_fd) {
                if (events[i].events & EPOLLIN) {
                    printf("Received new client connection");
                    int client_fd = accept(server_fd, nullptr, nullptr);
                    struct epoll_event event{};
                    event.data.fd = client_fd;
                    event.events = EPOLLIN;
                    epoll_ctl(efd, EPOLL_CTL_ADD, client_fd, &event);
                }
            } 
            else {
                if (events[i].events & (EPOLLERR | EPOLLHUP)) {
                    printf("Client has disconnected");
                    epoll_ctl(efd, EPOLL_CTL_DEL, events[i].data.fd, nullptr);
                    close(events[i].data.fd);
                    clientSwapchains.erase(clientSwapchains.begin(), clientSwapchains.end());
                    continue;
                }
                
                if (events[i].events & EPOLLIN) {
                    int request_code;
                    int size = read(events[i].data.fd, &request_code, 4);
                    if (size <= 0)
                        continue;
                            
                    switch (request_code) {
                        case ADD_CLIENT_SWAPCHAIN:
                        {
                            uint8_t id;
                            uint32_t imageCount;
                            uint32_t windowId;
                                    
                            read(events[i].data.fd, &id, 1);
                            read(events[i].data.fd, &imageCount, 4);
                            read(events[i].data.fd, &windowId, 4);
                            
                            auto window = windowManager->getWindow(windowId);
                            if (!window)
                                continue;
                                    
                            printf("Received new swapchain from client, id %d images %d", id, imageCount);
                            
                            auto swapchain = std::make_unique<DisplayXSwapchain>();
                            swapchain->id = id;
                            swapchain->window = window;
                            swapchain->images.resize(imageCount);
                                    
                            for (uint32_t j = 0; j < imageCount; j++) {
                                auto drawable = std::make_unique<Drawable>();
                                drawable->id = -1;
                                drawable->width = window->width;
                                drawable->height = window->height;
                                drawable->data = nullptr;
                                AHardwareBuffer_recvHandleFromUnixSocket(events[i].data.fd, &drawable->ahb);
                                AHardwareBuffer_Desc outDesc{};
                                AHardwareBuffer_describe(drawable->ahb, &outDesc);
                                drawable->stride = outDesc.stride;
                                drawable->format = outDesc.format;
                                drawable->isDirectContent = false;
                                drawable->isDisplayX = true;
                                drawable->drawableObj = nullptr;
                                drawable->sync_fence = -1;
                                
                                swapchain->images[j] = std::move(drawable);
                            }
                             
                            if (window->parent) window->parent->surface = window;
                            clientSwapchains[id] = std::move(swapchain);
                            break;
                        }    
                        case PRESENT_IMAGE:
                        {
                            uint8_t id;
                            int index;
                            int fence;
                            uint64_t present_id;
                                    
                            read(events[i].data.fd, &id, 1);
                            read(events[i].data.fd, &index, 4);
                            
                            fence = readFD(events[i].data.fd);
                            
                            read(events[i].data.fd, &present_id, 8);
                            
                            auto swapchain = clientSwapchains[id].get();
                            if (!swapchain) {
                                if (fence >= 0) close(fence);
                                continue;
                            }
                            
                            auto drawable = swapchain->images.at(index).get();
                            if (!drawable) {
                                if (fence >= 0) close(fence);
                                continue;
                            }
                            
                            auto lock = presentLock.lock();   
                            
                            swapchain->window->externalContent = drawable;
                            auto presentRequest = std::make_unique<PresentRequest>();
                            presentRequest->drawable = drawable;
                            presentRequest->sync_fence = fence;
                            presentRequest->presentId = present_id;
                            presentRequest->clientFd = events[i].data.fd;
                            presentRequest->window = swapchain->window;
                            presentRequest->swapchainId = id;
                            
                            if (auto superseded = presentRequests.push(std::move(presentRequest))) {
                                if (superseded->sync_fence >= 0) close(superseded->sync_fence);
                                sendCompleteAck(superseded);
                            }
                            if (xServer->isShowFPS.load(std::memory_order_relaxed))
                                env->CallVoidMethod(xServer->xserverDisplayActivity, cache->updateFrameRating, swapchain->window->windowObj);
                            if (!presentRR) presentLock.notify();
                            break;
                        }    
                        case DESTROY_CLIENT_SWAPCHAIN: {
                            uint8_t id;
                            read(events[i].data.fd, &id, 1);
                            
                            auto swapchain = clientSwapchains[id].get();
                            if (!swapchain)
                                continue;

                            {
                                // Clear dangling FrameGen reference before freeing swapchain images.
                                auto lock = presentLock.lock();
                                for (const auto &img : swapchain->images) {
                                    if (img && img.get() == prevFrameGenDrawable) {
                                        prevFrameGenDrawable = nullptr;
                                        lastFrameGenArrivalTime = std::chrono::steady_clock::time_point{};
                                        break;
                                    }
                                }
                                if (swapchain->window) {
                                    swapchain->window->externalContent = nullptr;
                                }
                            }
                            clientSwapchains.erase(id);
                            break;
                        }
                        default:
                            break;            
                    }
                }
            }
        }
    }
}

void DisplayX::eventThreadLoop() {
    bool restoreState = false;
    this->env = cache->getEnv();
    
    while (true) {
        std::function<void()> func = nullptr;
        
        auto lock = eventLock.lock();
        eventLock.wait(lock, [&]{ 
            return stopped || state != State::NONE || !eventQueue.empty() || cursorUpdate;
        });
        
        if (stopped) {
            printf("Stopping eventThread");
            cache->detachEnv(env);
            return;
        }
        
        auto currState = state;
        state = State::NONE;
        
        if (currState == State::PAUSE) {
            printf("Received state PAUSE");
            paused = true;
            eventLock.notify();
        }
            
        if (currState == State::RESUME) {
            printf("Received state RESUME");
            paused = false;
            restoreState = true;
            eventLock.notify();
        }
        
        if (currState == State::CREATE_SURFACE) {
            printf("Received state CREATE_SURFACE");
            createRootWindowControl();
            hasSurface = true;
            eventLock.notify();
        }
            
        if (currState == State::CHANGE_SURFACE) {
            printf("Received state CHANGE_SURFACE");
            resizeRootWindow();
            surfaceChanged = true;
            eventLock.notify();
        }
            
        if (hasSurface && restoreState) {
            printf("Restoring state after resume");
            restoreControlState();
            restoreState = false;
        }
            
        if (currState == State::DESTROY_SURFACE) {
            printf("Received state DESTROY_SURFACE");
            hasSurface = false;
            surfaceChanged = false;
            destroyRootWindowControl();
            eventLock.notify();
        }
        
        if (!eventQueue.empty() && hasSurface && surfaceChanged && !paused) {
            func = eventQueue.front();
            eventQueue.pop();
        }
        
        lock.unlock();
        
        if (func) {
            func();
            {
                auto l = presentLock.lock();
                eventsPending--;
            }
            presentLock.notify();
        }
        
        if (cursorUpdate) {
            updateCursorPosition();
            cursorUpdate = false;
        }
    }
}

int64_t DisplayX::getCurrentTimeNanos() {
    struct timespec ts{};
    
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

void DisplayX::onCommitCallback(void *context, ASurfaceTransactionStats *stats) {
    // SurfaceFlinger commit callback
}

void DisplayX::sendCompleteAck(const std::unique_ptr<PresentRequest> &request) {
    if (!request) return;
    if (request->clientFd >= 0 && request->drawable && request->drawable->isDisplayX) {
        int requestCode = 4;
        write(request->clientFd, &requestCode, 4);
        write(request->clientFd, &request->swapchainId, 1);
        write(request->clientFd, &request->presentId, 8);
    }
}

void DisplayX::applyFrameRateHint(ASurfaceTransaction *transaction, ASurfaceControl *control, float hz) {
    if (!transaction || !control || hz <= 10.0f) return;
    {
        std::lock_guard<std::mutex> lock(frameRateMutex);
        auto it = appliedFrameRates.find(control);
        if (it != appliedFrameRates.end() && std::fabs(it->second - hz) < 0.5f) return;
    }
    // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE = 1
    // ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS = 0
    if (pfnASurfaceTransactionSetFrameRateWithChangeStrategy) {
        pfnASurfaceTransactionSetFrameRateWithChangeStrategy(transaction, control, hz, 1, 0);
        std::lock_guard<std::mutex> lock(frameRateMutex);
        appliedFrameRates[control] = hz;
    } else if (pfnASurfaceTransactionSetFrameRate) {
        pfnASurfaceTransactionSetFrameRate(transaction, control, hz, 1);
        std::lock_guard<std::mutex> lock(frameRateMutex);
        appliedFrameRates[control] = hz;
    }
}

void DisplayX::onCompleteCallback(void *context, ASurfaceTransactionStats *stats) {
    std::unique_ptr<OnCompleteContext> completeContext(static_cast<OnCompleteContext *>(context));
    
    for (auto &request : completeContext->requests) {
        sendCompleteAck(request);
    }
}

void DisplayX::ensureFrameGenBuffers(int width, int height, bool needsCpuAccess) {
    if (frameGenBuffers[0]
        && frameGenBufferWidth == width
        && frameGenBufferHeight == height
        && frameGenBuffersCpuAccessible == needsCpuAccess) {
        return;
    }
    releaseFrameGenBuffers();

    AHardwareBuffer_Desc desc{};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
#ifndef AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER
#define AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER (1ULL << 24)
#endif
    // Preserve hardware framebuffer compression (UBWC on Adreno, AFBC on Mali) and
    // HWC direct-scanout eligibility for GPU-only FrameGen (Mode 1). Only add CPU
    // read/write flags when the CPU NEON fallback (Mode 2) explicitly locks the buffer.
    desc.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                 AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                 AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
    if (needsCpuAccess) {
        desc.usage |= AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN |
                      AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN |
                      AHARDWAREBUFFER_USAGE_GPU_DATA_BUFFER;
    }

    int res0 = AHardwareBuffer_allocate(&desc, &frameGenBuffers[0]);
    int res1 = AHardwareBuffer_allocate(&desc, &frameGenBuffers[1]);
    if (res0 == 0 && res1 == 0) {
        frameGenBufferWidth = width;
        frameGenBufferHeight = height;
        frameGenBuffersCpuAccessible = needsCpuAccess;
        printf("DisplayX FrameGen: Allocated dual intermediate AHardwareBuffers (%dx%d, cpuAccess=%d)",
               width, height, needsCpuAccess ? 1 : 0);
    } else {
        printf("DisplayX FrameGen: Failed to allocate intermediate AHardwareBuffers (res0=%d, res1=%d)", res0, res1);
        releaseFrameGenBuffers();
    }
}

void DisplayX::releaseFrameGenBuffers() {
    if (effectComposer) {
        effectComposer->cleanupAHBImages();
    }
    for (int i = 0; i < 2; i++) {
        if (frameGenBuffers[i]) {
            AHardwareBuffer_release(frameGenBuffers[i]);
            frameGenBuffers[i] = nullptr;
        }
    }
    frameGenBufferWidth = 0;
    frameGenBufferHeight = 0;
    frameGenBuffersCpuAccessible = false;
    prevFrameGenDrawable = nullptr;
    lastFrameGenArrivalTime = std::chrono::steady_clock::time_point{};
    smoothedFrameIntervalNs = 16666667LL;
}

void DisplayX::presentThreadLoop() {
    ASurfaceTransaction *presentTransaction = pfnASurfaceTransactionCreate();
    ASurfaceTransaction *syntheticTransaction = pfnASurfaceTransactionCreate();
    
    if (isPerformanceHintAPIAvailable() && perfMode) {
        performanceHintManager = pfnAPerformanceHintGetManager();
        float hz = (xServer && xServer->refreshRate > 10.0f) ? xServer->refreshRate : 60.0f;
        int64_t targetWorkDuration = static_cast<int64_t>(1000000000.0 / static_cast<double>(hz));
    
        int tid = gettid();
        std::vector<int32_t> tids{tid};
        performanceHintSession = pfnAPerformanceHintCreateSession(performanceHintManager,
            tids.data(), tids.size(), targetWorkDuration);
    }     
    
    while(true) {
        auto lock = presentLock.lock();
        
        presentLock.wait(lock, [&]{ 
            return stopped || (eventsPending == 0 && ((requestUpdate && presentRR) || (!presentRequests.empty() && !presentRR)) && hasSurface && surfaceChanged && !paused);
        });
        
        if (stopped) {
            printf("Stopping presentThread");
            cache->detachEnv(env);
            break;
        }
        
        std::queue<std::unique_ptr<PresentRequest>> requests;
        
        while (!presentRequests.empty()) {
            auto presentRequest = presentRequests.pop();
            requests.push(std::move(presentRequest));
        }
        
        if (vsyncId > -1) pfnASurfaceTransactionSetFrameTimeline(presentTransaction, vsyncId);
        
        if (presentRR) requestUpdate = false;
        lock.unlock();

        int64_t workStartNs = getCurrentTimeNanos();
        int64_t totalSleepNs = 0;
        
        auto completeContext = std::make_unique<OnCompleteContext>();
        
        while (!requests.empty()) {
            auto presentRequest = std::move(requests.front());
            requests.pop();
            
            auto window = presentRequest->window;
            if (!window || !window->control) {
                if (presentRequest->sync_fence >= 0) {
                    close(presentRequest->sync_fence);
                    presentRequest->sync_fence = -1;
                }
                sendCompleteAck(presentRequest);
                continue;
            }
        
            auto drawable = presentRequest->drawable;
            if (!drawable) {
                if (presentRequest->sync_fence >= 0) {
                    close(presentRequest->sync_fence);
                    presentRequest->sync_fence = -1;
                }
                sendCompleteAck(presentRequest);
                continue;
            }
        
            if (!window->enabled) {
                pfnASurfaceTransactionSetBuffer(presentTransaction, window->control, nullptr, presentRequest->sync_fence);
                presentRequest->sync_fence = -1;
                if (drawable->isDisplayX) {
                    completeContext->requests.push_back(std::move(presentRequest));
                }
            }
            else {
                int fgMode = (effectComposer && !frameGenThermalSkip.load(std::memory_order_relaxed))
                        ? effectComposer->getFrameGenMode()
                        : 0;
                // Skip FrameGen on degenerate 1x1 surfaces (matches Ludashi 4547784).
                if (fgMode > 0 && drawable->ahb && drawable->width > 1 && drawable->height > 1) {
                    ensureFrameGenBuffers(drawable->width, drawable->height, fgMode == FRAME_GEN_NPU);
                    if (frameGenBuffers[0] && prevFrameGenDrawable && prevFrameGenDrawable->ahb && prevFrameGenDrawable != drawable) {
                        auto arrivalTime = std::chrono::steady_clock::now();
                        if (lastFrameGenArrivalTime.time_since_epoch().count() > 0) {
                            int64_t deltaNs = std::chrono::duration_cast<std::chrono::nanoseconds>(arrivalTime - lastFrameGenArrivalTime).count();
                            if (deltaNs >= 4000000LL && deltaNs <= 100000000LL) {
                                smoothedFrameIntervalNs = (smoothedFrameIntervalNs * 3 + deltaNs) / 4;
                            }
                        } else {
                            float hz = (xServer && xServer->refreshRate > 10.0f) ? xServer->refreshRate : 60.0f;
                            smoothedFrameIntervalNs = static_cast<int64_t>(1000000000.0 / static_cast<double>(hz));
                        }
                        lastFrameGenArrivalTime = arrivalTime;

                        int64_t halfIntervalNs = std::clamp<int64_t>(smoothedFrameIntervalNs / 2, 2000000, 50000000);
                        auto nativeDeadline = arrivalTime + std::chrono::nanoseconds(halfIntervalNs);

                        AHardwareBuffer *interBuffer = frameGenBuffers[frameGenBufferIdx];
                        frameGenBufferIdx = (frameGenBufferIdx + 1) % 2;

                        bool genOk = effectComposer->generateFrame(prevFrameGenDrawable, drawable, interBuffer);
                        auto genDoneTime = std::chrono::steady_clock::now();

                        if (genOk) {
                            // Use a dedicated transaction so synthetic frames never re-apply
                            // earlier windows' pending setBuffer calls or disturb vsyncId order.
                            if (genDoneTime < nativeDeadline && presentRequests.empty()) {
                                pfnASurfaceTransactionSetBuffer(syntheticTransaction, window->control, interBuffer, -1);
                                pfnASurfaceTransactionSetBufferTransparency(syntheticTransaction, window->control, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
                                pfnASurfaceTransactionApply(syntheticTransaction);

                                auto remainingWait = nativeDeadline - std::chrono::steady_clock::now();
                                if (remainingWait > std::chrono::nanoseconds(200000LL)) {
                                    auto sleepStart = std::chrono::steady_clock::now();
                                    std::this_thread::sleep_for(remainingWait);
                                    auto sleepEnd = std::chrono::steady_clock::now();
                                    totalSleepNs += std::chrono::duration_cast<std::chrono::nanoseconds>(sleepEnd - sleepStart).count();
                                }
                            }
                            // If genDoneTime >= nativeDeadline: synthetic work exceeded midpoint deadline.
                            // Dropping the late synthetic frame avoids delaying native frame presentation.
                        }
                    } else {
                        lastFrameGenArrivalTime = std::chrono::steady_clock::now();
                    }
                    prevFrameGenDrawable = drawable;
                }

                AHardwareBuffer *presentBuffer = (effectComposer && effectComposer->isSuitableForColorSwap(drawable))
                        ? drawable->composerTexture->dstBuffer
                        : drawable->ahb;
                pfnASurfaceTransactionSetBuffer(presentTransaction, window->control, presentBuffer, presentRequest->sync_fence);
                presentRequest->sync_fence = -1;

                // Clear stale parent surface buffers when presenting upscaled frames (matches Ludashi c0a80dc).
                if (presentBuffer && window->width > 0 && window->height > 0 && windowManager) {
                    AHardwareBuffer_Desc bDesc{};
                    AHardwareBuffer_describe(presentBuffer, &bDesc);
                    Window *rootWin = windowManager->getRootWindow();
                    if (rootWin && (static_cast<int>(bDesc.width) > window->width && static_cast<int>(bDesc.height) > window->height)) {
                        Window *parent = window->parent;
                        while (parent && parent != rootWin) {
                            if (parent->control) {
                                pfnASurfaceTransactionSetBuffer(presentTransaction, parent->control, nullptr, -1);
                            }
                            parent = parent->parent;
                        }
                    }
                }
                
                pfnASurfaceTransactionSetBufferTransparency(presentTransaction, window->control, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
                float hintHz = (xServer && xServer->refreshRate > 10.0f) ? xServer->refreshRate : 60.0f;
                applyFrameRateHint(presentTransaction, window->control, hintHz);
                if (drawable->isDisplayX) {
                   completeContext->requests.push_back(std::move(presentRequest));
                }    
                if (!window->backPressureEnabled && pfnASurfaceTransactionSetEnableBackPressure && backPressure)  {
                    pfnASurfaceTransactionSetEnableBackPressure(presentTransaction, window->control, true);
                    window->backPressureEnabled = true;
                }
            }
        }
        
        if (perfMode && pfnASurfaceTransactionSetOnCommit) pfnASurfaceTransactionSetOnCommit(presentTransaction, this, DisplayX::onCommitCallback);
        if (!completeContext->requests.empty()) pfnASurfaceTransactionSetOnComplete(presentTransaction, completeContext.release(), DisplayX::onCompleteCallback);
        pfnASurfaceTransactionApply(presentTransaction);

        // Phase 7: Report actual measured work duration (excluding pacing sleep) to Android Performance Hint API
        int64_t workEndNs = getCurrentTimeNanos();
        int64_t activeDurationNs = (workEndNs - workStartNs) - totalSleepNs;
        if (activeDurationNs > 0 && isPerformanceHintAPIAvailable() && performanceHintSession && perfMode) {
            pfnAPerformanceHintReportActualWorkDuration(performanceHintSession, activeDurationNs);
        }
    }
    
    if (isPerformanceHintAPIAvailable() && performanceHintSession) {
        pfnAPerformanceHintCloseSession(performanceHintSession);
    }
    if (pfnASurfaceTransactionDelete) {
        if (syntheticTransaction) pfnASurfaceTransactionDelete(syntheticTransaction);
        if (presentTransaction) pfnASurfaceTransactionDelete(presentTransaction);
    }
}

void DisplayX::start() {
    void* handle = dlopen("libandroid.so", RTLD_NOW);
    pfnASurfaceTransactionSetPosition = reinterpret_cast<PFNASURFACETRANSACTIONSETPOSITION>(dlsym(handle,"ASurfaceTransaction_setPosition"));
    pfnASurfaceTransactionSetBuffer = reinterpret_cast<PFNASURFACETRANSACTIONSETBUFFER>(dlsym(handle,"ASurfaceTransaction_setBuffer"));
    pfnASurfaceTransactionSetGeometry = reinterpret_cast<PFNASURFACETRANSACTIONSETGEOMETRY>(dlsym(handle,"ASurfaceTransaction_setGeometry"));
    pfnASurfaceTransactionSetZOrder = reinterpret_cast<PFNASURFACETRANSACTIONSETZORDER>(dlsym(handle,"ASurfaceTransaction_setZOrder"));
    pfnASurfaceTransactionSetVisibility = reinterpret_cast<PFNASURFACETRANSACTIONSETVISIBILITY>(dlsym(handle,"ASurfaceTransaction_setVisibility"));
    pfnASurfaceTransactionReparent = reinterpret_cast<PFNASURFACETRANSACTIONREPARENT>(dlsym(handle,"ASurfaceTransaction_reparent"));
    pfnASurfaceTransactionSetOnComplete = reinterpret_cast<PFNASURFACETRANSACTIONSETONCOMPLETE>(dlsym(handle,"ASurfaceTransaction_setOnComplete"));
    pfnASurfaceTransactionSetOnCommit = reinterpret_cast<PFNASURFACETRANSACTIONSETONCOMMIT>(dlsym(handle,"ASurfaceTransaction_setOnCommit"));
    pfnASurfaceTransactionSetEnableBackPressure = reinterpret_cast<PFNASURFACETRANSACTIONSETENABLEBACKPRESSURE>(dlsym(handle,"ASurfaceTransaction_setEnableBackPressure"));
    pfnASurfaceTransactionSetBufferAlpha = reinterpret_cast<PFNASURFACETRANSACTIONSETBUFFERALPHA>(dlsym(handle, "ASurfaceTransaction_setBufferAlpha"));
    pfnASurfaceTransactionSetBufferTransparency = reinterpret_cast<PFNASURFACETRANSACTIONSETBUFFERTRANSPARENCY>(dlsym(handle, "ASurfaceTransaction_setBufferTransparency"));
    pfnASurfaceTransactionStatsGetPresentFenceFd = reinterpret_cast<PFNASURFACETRANSACTIONSTATSGETPRESENTFENCEFD>(dlsym(handle, "ASurfaceTransactionStats_getPresentFenceFd"));
    pfnASurfaceTransactionSetFrameTimeline = reinterpret_cast<PFNASURFACETRANSACTIONSETFRAMETIMELINE>(dlsym(handle, "ASurfaceTransaction_setFrameTimeline"));
    pfnASurfaceTransactionSetFrameRate = reinterpret_cast<PFNASURFACETRANSACTIONSETFRAMERATE>(dlsym(handle, "ASurfaceTransaction_setFrameRate"));
    pfnASurfaceTransactionSetFrameRateWithChangeStrategy = reinterpret_cast<PFNASURFACETRANSACTIONSETFRAMERATEWITHCHANGESTRATEGY>(dlsym(handle, "ASurfaceTransaction_setFrameRateWithChangeStrategy"));

    pfnASurfaceTransactionCreate = reinterpret_cast<PFNASURFACETRANSACTIONCREATE>(dlsym(handle,"ASurfaceTransaction_create"));
    pfnASurfaceTransactionDelete = reinterpret_cast<PFNASURFACETRANSACTIONDELETE>(dlsym(handle,"ASurfaceTransaction_delete"));
    pfnASurfaceTransactionApply = reinterpret_cast<PFNASURFACETRANSACTIONAPPLY>(dlsym(handle,"ASurfaceTransaction_apply"));

    pfnASurfaceControlAcquire = reinterpret_cast<PFNASURFACECONTROLACQUIRE>(dlsym(handle,"ASurfaceControl_acquire"));
    pfnASurfaceControlRelease = reinterpret_cast<PFNASURFACECONTROLRELEASE>(dlsym(handle,"ASurfaceControl_release"));
    pfnASurfaceControlCreate = reinterpret_cast<PFNASURFACECONTROLCREATE>(dlsym(handle,"ASurfaceControl_create"));
    pfnASurfaceControlCreateFromWindow = reinterpret_cast<PFNASURFACECONTROLCREATEFROMWINDOW>(dlsym(handle,"ASurfaceControl_createFromWindow"));

    pfnAChoreographerGetInstance = reinterpret_cast<PFNACHOREOGRAPHERGETINSTANCE>(dlsym(handle,"AChoreographer_getInstance"));
    pfnAChoreographerPostFrameCallback64 = reinterpret_cast<PFNACHOREOGRAPHERPOSTFRAMECALLBACK64>(dlsym(handle,"AChoreographer_postFrameCallback64"));
    pfnAChoreographerPostVsyncCallback = reinterpret_cast<PFNACHOREOGRAPHERPOSTVSYNCCALLBACK>(dlsym(handle, "AChoreographer_postVsyncCallback"));
    pfnAChoreographerGetFrameTimelineVsyncId = reinterpret_cast<PFNACHOREOGRAPHERGETFRAMETIMELINEVSYNCID>(dlsym(handle, "AChoreographerFrameCallbackData_getFrameTimelineVsyncId"));
    pfnAChoreographerGetPreferredTimelineIndex = reinterpret_cast<PFNACHOREOGRAPHERGETPREFERREDTIMELINEINDEX>(dlsym(handle, "AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex"));
    
    pfnAPerformanceHintGetManager = reinterpret_cast<PFNAPERFORMANCEHINTGETMANAGER>(dlsym(handle, "APerformanceHint_getManager"));
    pfnAPerformanceHintCreateSession = reinterpret_cast<PFNAPERFORMANCEHINTCREATESESSION>(dlsym(handle, "APerformanceHint_createSession"));
    pfnAPerformanceHintReportActualWorkDuration = reinterpret_cast<PFNAPERFORMANCEHINTREPORTACTUALWORKDURATION>(dlsym(handle, "APerformanceHint_reportActualWorkDuration"));
    pfnAPerformanceHintUpdateTargetWorkDuration = reinterpret_cast<PFNAPERFORMANCEHINTUPDATETARGETWORKDURATION>(dlsym(handle, "APerformanceHint_updateTargetWorkDuration"));
    pfnAPerformanceHintCloseSession = reinterpret_cast<PFNAPERFORMANCEHINTCLOSESESSION>(dlsym(handle, "APerformanceHint_closeSession"));
        
    eventThread = std::thread(&DisplayX::eventThreadLoop, this);
    networkThread = std::thread(&DisplayX::networkThreadLoop, this);
    presentThread = std::thread(&DisplayX::presentThreadLoop, this);
   
    this->choreographer = pfnAChoreographerGetInstance();
    
    if (precisePresentation && pfnAChoreographerPostVsyncCallback)
        pfnAChoreographerPostVsyncCallback(this->choreographer, DisplayX::onVsyncCallback, this);
    else     
        pfnAChoreographerPostFrameCallback64(this->choreographer, DisplayX::onFrameCallback64, this);
}

void DisplayX::stop() {
    stopped = true;
    eventLock.notify();
    presentLock.notify();
    releaseFrameGenBuffers();
}

void DisplayX::pause() {
    auto lock = eventLock.lock();
    state = State::PAUSE;
    eventLock.notify();
    eventLock.wait(lock, [&]{ return state == State::NONE; });
}

void DisplayX::resume() {
    auto lock = eventLock.lock();
    state = State::RESUME;
    eventLock.notify();
    eventLock.wait(lock, [&]{ return state == State::NONE; });
}

void DisplayX::createSurface(ANativeWindow *window) {
    auto lock = eventLock.lock();
    this->native_window = window;
    state = State::CREATE_SURFACE;
    eventLock.notify();
    eventLock.wait(lock, [&]{ return state == State::NONE; });
}

void DisplayX::changeSurface(int width, int height) {
    auto lock = eventLock.lock();
    this->surfaceWidth = width;
    this->surfaceHeight = height;
    state = State::CHANGE_SURFACE;
    eventLock.notify();
    eventLock.wait(lock, [&]{ return state == State::NONE; });
}

void DisplayX::destroySurface() {
    auto lock = eventLock.lock();
    this->native_window = nullptr;
    state = State::DESTROY_SURFACE;
    eventLock.notify();
    eventLock.wait(lock, [&]{ return state == State::NONE; });
}

void DisplayX::queueEvent(std::function<void()> func) {
    auto lock = eventLock.lock();
    {
        auto l = presentLock.lock();
        eventsPending++;
    }
    eventQueue.push(func);
    eventLock.notify();
}

void DisplayX::requestWindowUpdate(Window *window) {
    auto lock = presentLock.lock();
    
    if (!window || window->isHidden()) return;
    auto drawable = window->drawable.get();
    
    if (effectComposer->isSuitableForColorSwap(drawable))
        effectComposer->apply(drawable);
        
    auto presentRequest = std::make_unique<PresentRequest>();
    presentRequest->drawable = window->hasExternalContents() ? window->externalContent : drawable;
    presentRequest->sync_fence = -1;
    presentRequest->presentId = -1;
    presentRequest->clientFd = -1;
    presentRequest->window = window;
    
    if (auto superseded = presentRequests.push(std::move(presentRequest))) {
        if (superseded->sync_fence >= 0) close(superseded->sync_fence);
        sendCompleteAck(superseded);
    }
    if (!presentRR) presentLock.notify();
}

void DisplayX::requestCursorUpdate() {
    if (!cursorVisible) return;
    this->cursorUpdate = true;
}

void DisplayX::createWindowControl(Window *window) {
    if (!window->parent || !window->inputOutput) return;
        
    window->control = pfnASurfaceControlCreate(window->parent->control, "displayx");
    if (pfnASurfaceControlAcquire)    
        pfnASurfaceControlAcquire(window->control);
    
    pfnASurfaceTransactionSetZOrder(windowTransaction, window->control, window->z_order);
    pfnASurfaceTransactionSetVisibility(windowTransaction, window->control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    
    if (pfnASurfaceTransactionSetPosition) {
        pfnASurfaceTransactionSetPosition(windowTransaction, window->control, window->x, window->y);
    }
    else {
        ARect src{};
        ARect dst = {
            .left = window->x,
            .top = window->y,
            .right = window->x + window->width,
            .bottom = window->y + window->height
        };
        pfnASurfaceTransactionSetGeometry(windowTransaction, window->control, src, dst, 0);
    }  
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::destroyWindowControl(Window *window) {
    if (!window) return;
    if (!window->control) return;
    
    {
        std::lock_guard<std::mutex> lock(frameRateMutex);
        appliedFrameRates.erase(window->control);
    }
    pfnASurfaceControlRelease(window->control);
    window->control = nullptr;
}

void DisplayX::mapWindow(Window *window) {
    if (!window->control) return;
    
    if (!windowManager->getUnviewableWMClass().empty() && !strcmp(window->className.c_str(), windowManager->getUnviewableWMClass().c_str()))
        window->enabled = false;
    
    pfnASurfaceTransactionSetVisibility(windowTransaction, window->control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::unmapWindow(Window *window) {
    if (!window->control) return;
    
    pfnASurfaceTransactionSetVisibility(windowTransaction, window->control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::changeGeometry(Window *window, bool resized) {
    if (!window->control) return;
    
    if (resized)
        pfnASurfaceTransactionSetBuffer(windowTransaction, window->control, nullptr, -1);
    
    if (pfnASurfaceTransactionSetPosition) {
        pfnASurfaceTransactionSetPosition(windowTransaction, window->control, window->x, window->y);
    }
    else {
        ARect src{};
        ARect dst = {
            .left = window->x,
            .top = window->y,
            .right = window->x + window->width,
            .bottom = window->y + window->height
        };
        pfnASurfaceTransactionSetGeometry(windowTransaction, window->control, src, dst, 0);
    }
    
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::changeZOrder(Window *window) {
    pfnASurfaceTransactionSetZOrder(windowTransaction, window->control, window->z_order);
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::updateCursor(Cursor *cursor) {
    pfnASurfaceTransactionSetBuffer(cursorTransaction, cursorManager->control, cursor && (cursor->visible && cursorVisible) ? cursor->image->ahb : nullptr, -1);
    pfnASurfaceTransactionApply(cursorTransaction);
}

void DisplayX::updateCursorPosition() {
    if (!cursorManager->control) return;
    
    jobject pointWindowObj = env->CallObjectMethod(xServer->inputDeviceManager, cache->getPointWindow);
    jint id = env->GetIntField(pointWindowObj, cache->windowID);
    auto pointWindow = windowManager->getWindow(id);
    auto cursor = (pointWindow != nullptr) ? pointWindow->cursor : nullptr;
    auto rootCursor = cursorManager->getRootCursor();
    int x = std::clamp(cursorManager->pointer.posX, 0, windowManager->getRootWindow()->width - 1);
    int y = std::clamp(cursorManager->pointer.posY, 0, windowManager->getRootWindow()->height - 1);
    
    if (cursorVisible || (cursor && cursor->visible)) {
        if (pfnASurfaceTransactionSetPosition) {
            pfnASurfaceTransactionSetPosition(cursorTransaction, cursorManager->control, x, y);
        }
        else {
            auto& cursorImage = (cursor != nullptr) ? cursor->image : rootCursor->image;
            ARect src{};
            ARect dst = {
                .left = x,
                .top = y,
                .right = x + cursorImage->width,
                .bottom = y + cursorImage->height
            };
            pfnASurfaceTransactionSetGeometry(cursorTransaction, cursorManager->control, src, dst, 0);
        }
        
        pfnASurfaceTransactionApply(cursorTransaction);
    }
    else {
        pfnASurfaceTransactionSetVisibility(cursorTransaction, cursorManager->control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        pfnASurfaceTransactionApply(cursorTransaction);
    }
}

void DisplayX::createRootCursorControl() {
    int ret;
    
    auto rootCursor = cursorManager->getRootCursor();
    auto rootWindow = windowManager->getRootWindow();
    if (!rootCursor || !rootWindow) return;
    
    cursorManager->control = pfnASurfaceControlCreate(rootWindow->control, "displayx");
    if (pfnASurfaceControlAcquire)
        pfnASurfaceControlAcquire(cursorManager->control);
    
    cursorTransaction = pfnASurfaceTransactionCreate();
}

void DisplayX::showCursor() {
    if (!cursorManager->control) createRootCursorControl();
    
    auto rootCursor = cursorManager->getRootCursor();
    if (!rootCursor) return;
    
    pfnASurfaceTransactionSetBuffer(cursorTransaction, cursorManager->control, rootCursor->image->ahb, -1);
    pfnASurfaceTransactionSetVisibility(cursorTransaction, cursorManager->control, cursorVisible ? ASURFACE_TRANSACTION_VISIBILITY_SHOW : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    pfnASurfaceTransactionSetZOrder(cursorTransaction, cursorManager->control, INT32_MAX);
    pfnASurfaceTransactionApply(cursorTransaction);
}

void DisplayX::reparentWindow(Window *window, Window *parent) {
    if (!window->control) return;
    
    pfnASurfaceTransactionReparent(windowTransaction, window->control, parent->control);
    if (pfnASurfaceTransactionSetPosition) {
        pfnASurfaceTransactionSetPosition(windowTransaction, window->control, window->x, window->y);
    }
    else {
        ARect src{};
        ARect dst = {
            .left = window->x,
            .top = window->y,
            .right = window->x + window->width,
            .bottom = window->y + window->height
        };
        pfnASurfaceTransactionSetGeometry(windowTransaction, window->control, src, dst, 0);
    }
    
    pfnASurfaceTransactionApply(windowTransaction);
}

bool DisplayX::isPerformanceHintAPIAvailable() {
    return pfnAPerformanceHintGetManager &&
           pfnAPerformanceHintCreateSession &&
           pfnAPerformanceHintUpdateTargetWorkDuration &&
           pfnAPerformanceHintReportActualWorkDuration &&
           pfnAPerformanceHintCloseSession;
}

void DisplayX::createRootWindowControl() {
    int ret;
    
    auto rootWindow = windowManager->getRootWindow();
    if (!rootWindow) return;
    
    rootWindow->control = pfnASurfaceControlCreateFromWindow(this->native_window, "displayx");
    if (pfnASurfaceControlAcquire)      
        pfnASurfaceControlAcquire(rootWindow->control);
 
    windowTransaction = pfnASurfaceTransactionCreate();
}

void DisplayX::destroyRootWindowControl() {
    this->native_window = nullptr;
    pfnASurfaceTransactionDelete(windowTransaction);
    
    auto rootWindow = windowManager->getRootWindow();
    if (!rootWindow) return;
    if (!rootWindow->control) return;

    pfnASurfaceControlRelease(rootWindow->control);
    rootWindow->control = nullptr;
}

void DisplayX::destroyRootCursorControl() {
    pfnASurfaceTransactionDelete(cursorTransaction);
    
    auto rootCursor = cursorManager->getRootCursor();
    if (!rootCursor) return;
    
    if (rootCursor->image->ahb) {
        AHardwareBuffer_release(rootCursor->image->ahb);
        rootCursor->image->ahb = nullptr;
    }
    
    if (!cursorManager->control) return;

    pfnASurfaceControlRelease(cursorManager->control);
    cursorManager->control = nullptr;
}

void DisplayX::resizeRootWindow() {
    auto rootWindow = windowManager->getRootWindow();
    if (!rootWindow) return;
    
    viewTransformation.update(surfaceWidth, surfaceHeight, rootWindow->width, rootWindow->height);
    
    ARect src{};
    ARect dst{};
    
    if (fullscreen) {
        src.left = viewTransformation.viewOffsetX;
        src.top = viewTransformation.viewOffsetY;
        src.right = viewTransformation.viewOffsetX + viewTransformation.viewWidth;
        src.bottom = viewTransformation.viewOffsetY + viewTransformation.viewHeight;
        
        dst.left = 0;
        dst.top = 0;
        dst.right = surfaceWidth;
        dst.bottom = surfaceHeight;
    }
    else {
        src.left = 0;
        src.top = 0;
        src.right = surfaceWidth;
        src.bottom = surfaceHeight;
        
        dst.left = viewTransformation.viewOffsetX;
        dst.top = viewTransformation.viewOffsetY;
        dst.right = viewTransformation.viewOffsetX + viewTransformation.viewWidth;
        dst.bottom = viewTransformation.viewOffsetY + viewTransformation.viewHeight;
    }
    
    pfnASurfaceTransactionSetGeometry(windowTransaction, rootWindow->control, src, dst, 0);
    pfnASurfaceTransactionSetBuffer(windowTransaction, rootWindow->control, rootWindow->drawable->ahb, -1);
    pfnASurfaceTransactionSetZOrder(windowTransaction, rootWindow->control, rootWindow->z_order);
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::restoreControlState() {
    const auto& windowTree = windowManager->getWindowTree();
    auto rootWindow = windowManager->getRootWindow();
    
    for (const auto& entry : windowTree) {
        auto window = entry.second.get();
        if (window == rootWindow) continue;
        if (!window->control || !window->parent->control) continue;
        
        pfnASurfaceTransactionReparent(windowTransaction, window->control, window->parent->control);
        pfnASurfaceTransactionApply(windowTransaction);
    }
    
    if (cursorManager->control && rootWindow->control) {
        pfnASurfaceTransactionReparent(cursorTransaction, cursorManager->control, rootWindow->control);
        pfnASurfaceTransactionApply(cursorTransaction);
    }
}

void DisplayX::toggleFullscreen() {
    auto rootWindow = windowManager->getRootWindow();
    if (!rootWindow) return;
    
    fullscreen = !fullscreen;
    
    ARect src{};
    ARect dst{};
    
    if (fullscreen) {
        src.left = viewTransformation.viewOffsetX;
        src.top = viewTransformation.viewOffsetY;
        src.right = viewTransformation.viewOffsetX + viewTransformation.viewWidth;
        src.bottom = viewTransformation.viewOffsetY + viewTransformation.viewHeight;
        
        dst.left = 0;
        dst.top = 0;
        dst.right = surfaceWidth;
        dst.bottom = surfaceHeight;
    }
    else {
        src.left = 0;
        src.top = 0;
        src.right = surfaceWidth;
        src.bottom = surfaceHeight;
        
        dst.left = viewTransformation.viewOffsetX;
        dst.top = viewTransformation.viewOffsetY;
        dst.right = viewTransformation.viewOffsetX + viewTransformation.viewWidth;
        dst.bottom = viewTransformation.viewOffsetY + viewTransformation.viewHeight;
    }
    
    pfnASurfaceTransactionSetGeometry(windowTransaction, rootWindow->control, src, dst, 0);
    pfnASurfaceTransactionApply(windowTransaction);
}

void DisplayX::setPerformanceMode(bool perfMode) {
    this->perfMode = perfMode;
}

void DisplayX::setPresentRR(bool presentRR) {
    this->presentRR = presentRR;
}

void DisplayX::setBackPressure(bool backPressure) {
    this->backPressure = backPressure;
}

void DisplayX::setFrameGenThermalSkip(bool skip) {
    this->frameGenThermalSkip.store(skip, std::memory_order_relaxed);
}

void DisplayX::setPrecisePresentation(bool precisePresentation) {
    this->precisePresentation = precisePresentation;
}
