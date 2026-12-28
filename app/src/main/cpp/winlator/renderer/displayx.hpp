#pragma once

#include <string>
#include <algorithm>
#include <thread>
#include <functional>
#include <queue>
#include <cmath>
#include <dlfcn.h>
#include <unordered_map>
#include <unordered_set>
#include <condition_variable>
#include <android/choreographer.h>
#include <android/performance_hint.h>

#include "renderer_jni.hpp"
#include "view_transformation.hpp"
#include "window.hpp"
#include "effect_composer.hpp"
#include "cursor.hpp"

class DisplayX {
    private:
        enum class State {
            NONE,
            PAUSE,
            RESUME,
            CREATE_SURFACE,
            DESTROY_SURFACE,
            CHANGE_SURFACE
        };
        
        struct DisplayXLock {
           std::condition_variable cv;
           std::mutex mutex;
           
           std::unique_lock<std::mutex> lock() {
               return std::unique_lock<std::mutex>(mutex);
           }
           
           template<typename Predicate>
           void wait(std::unique_lock<std::mutex>& lock, Predicate pred) {
               cv.wait(lock, pred);
           }
           
           void notify() {
               cv.notify_all();
           }
        };
        
        struct PresentRequest {
            Drawable *drawable;
            int sync_fence;
            uint64_t presentId;
            uint8_t swapchainId;
            int clientFd;
            Window *window;
        };
        
        class PresentQueue {
            private:
                // FIFO window order + per-window latest request so newer frames replace stale
                // queued frames instead of being dropped (prevents queue backpressure collapse).
                std::queue<Window *> mOrder;
                std::unordered_map<Window *, std::unique_ptr<PresentRequest>> mPending;

            public:
                std::unique_ptr<PresentRequest> push(std::unique_ptr<PresentRequest> request) {
                    if (!request || !request->window)
                        return nullptr;

                    auto it = mPending.find(request->window);
                    if (it != mPending.end()) {
                        auto superseded = std::move(it->second);
                        it->second = std::move(request);
                        return superseded;
                    }

                    Window *win = request->window;
                    mPending.emplace(win, std::move(request));
                    mOrder.push(win);
                    return nullptr;
                }

                std::unique_ptr<PresentRequest> pop() {
                    while (!mOrder.empty()) {
                        Window *win = mOrder.front();
                        mOrder.pop();
                        auto it = mPending.find(win);
                        if (it != mPending.end()) {
                            auto val = std::move(it->second);
                            mPending.erase(it);
                            return val;
                        }
                    }
                    return nullptr;
                }

                bool empty() const {
                    return mPending.empty();
                }
        };
        
        struct DisplayXSwapchain {
            uint8_t id;
            Window *window;
            std::vector<std::unique_ptr<Drawable>> images;
        };
        
        struct OnCompleteContext {
            std::vector<std::unique_ptr<PresentRequest>> requests;
        };
        
        JNIEnv *env;
        int surfaceWidth;
        int surfaceHeight;
        AChoreographer *choreographer;
        ViewTransformation viewTransformation;
        ANativeWindow *native_window;
        
        APerformanceHintManager *performanceHintManager = nullptr;
        APerformanceHintSession *performanceHintSession = nullptr;
        
        DisplayXLock eventLock;
        DisplayXLock presentLock;
        
        ASurfaceTransaction *windowTransaction;
        ASurfaceTransaction *cursorTransaction;
        PresentQueue presentRequests;
        std::queue<std::function<void()>> eventQueue;
        
        std::thread eventThread;
        std::thread networkThread;
        std::thread presentThread;
        
        State state = State::NONE;
        std::atomic_bool paused{false};
        std::atomic_bool stopped{false};
        std::atomic_bool hasSurface{false};
        std::atomic_bool cursorUpdate{false};
        std::atomic_bool surfaceChanged{false};
        std::atomic_bool perfMode{true};
        std::atomic_bool presentRR{true};
        std::atomic_bool backPressure{false};
        std::atomic_bool precisePresentation{false};
        std::atomic_bool frameGenThermalSkip{false};
        std::mutex frameRateMutex;
        std::unordered_map<ASurfaceControl *, float> appliedFrameRates;
        
        bool requestUpdate = false;
        
        bool fullscreen = false;
        int eventsPending = 0;
        AVsyncId vsyncId = -1;

        // Frame Generation intermediate presentation buffers & pacing
        AHardwareBuffer *frameGenBuffers[2] = {nullptr, nullptr};
        int frameGenBufferIdx = 0;
        int frameGenBufferWidth = 0;
        int frameGenBufferHeight = 0;
        bool frameGenBuffersCpuAccessible = false;
        Drawable *prevFrameGenDrawable = nullptr;
        std::chrono::steady_clock::time_point lastFrameGenArrivalTime;
        int64_t smoothedFrameIntervalNs = 16666667LL;

        void ensureFrameGenBuffers(int width, int height, bool needsCpuAccess);
        void releaseFrameGenBuffers();
        
        void eventThreadLoop();
        void networkThreadLoop();
        void presentThreadLoop();
        static void onFrameCallback64(int64_t frameTimeNanos, void *data);
        static void onVsyncCallback(const AChoreographerFrameCallbackData* callbackData, void* data);
        static void onCommitCallback(void *context, ASurfaceTransactionStats *stats);
        static void onCompleteCallback(void *context, ASurfaceTransactionStats *stats);
        static void sendCompleteAck(const std::unique_ptr<PresentRequest> &request);
        void applyFrameRateHint(ASurfaceTransaction *transaction, ASurfaceControl *control, float hz);
        int64_t getCurrentTimeNanos();
        bool isPerformanceHintAPIAvailable();
        
        void createRootWindowControl();
        void createRootCursorControl();
        void resizeRootWindow();
        void destroyRootWindowControl();
        void destroyRootCursorControl();
        void restoreControlState();
        
    public:
        WindowManager *windowManager;
        CursorManager *cursorManager;
        JNIXServer *xServer;
        JNICache *cache;
        EffectComposer *effectComposer;
        
        bool cursorVisible = false;
        
        void start();
        void createSurface(ANativeWindow *window);
        void changeSurface(int width, int height);
        void destroySurface();
        void stop();
        void pause();
        void resume();
        
        void queueEvent(std::function<void()> func);
        void requestWindowUpdate(Window *window);
        void requestCursorUpdate();
        void updateCursorPosition();
        
        void createWindowControl(Window *window);
        void destroyWindowControl(Window *window);
        void mapWindow(Window *window);
        void unmapWindow(Window *window);
        void changeGeometry(Window *window, bool resized);
        void changeZOrder(Window *window);
        void reparentWindow(Window *window, Window *parent);
        void updateCursor(Cursor *cursor);
        void showCursor();
        void toggleFullscreen();
        void setPerformanceMode(bool perfMode);
        void setPresentRR(bool presentRR);
        void setBackPressure(bool backPressure);
        void setPrecisePresentation(bool precisePresentation);
        void setFrameGenThermalSkip(bool skip);
};