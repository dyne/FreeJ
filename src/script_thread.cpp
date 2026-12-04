#include "script_thread.h"

#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <thread>

#include <js/Initialization.h>
#include <SDL3/SDL.h>

namespace script_thread {
namespace {
struct Mailbox;
struct Request {
    const std::function<void()> &work;
    Mailbox &reply;
    std::exception_ptr failure{};
    Request *next = nullptr;
};

thread_local Mailbox *peer = nullptr;
thread_local bool owner_thread = false;

// Only the submitting stack owns a request. It stays alive until the reply
// closes. A nested request returns to this stack's mailbox, never to an
// unrelated caller waiting in the main queue.
struct Mailbox {
    std::mutex mutex;
    std::condition_variable ready;
    Request *head = nullptr;
    Request *tail = nullptr;
    bool closed = false;

    void submit(Request &request) {
        std::lock_guard lock(mutex);
        if (tail) tail->next = &request;
        else head = &request;
        tail = &request;
        ready.notify_one();
    }
    void close() {
        std::lock_guard lock(mutex);
        closed = true;
        ready.notify_one();
    }
    void serve() {
        for (;;) {
            Request *request;
            {
                std::unique_lock lock(mutex);
                auto available = [&] { return closed || head; };
                if (!owner_thread && SDL_WasInit(SDL_INIT_EVENTS) && SDL_IsMainThread()) {
                    // A frame already on the JS queue may need this caller to
                    // present a native window before it can admit our request.
                    if (!ready.wait_for(lock, std::chrono::milliseconds(2), available)) {
                        lock.unlock();
                        SDL_PumpEvents();
                        continue;
                    }
                } else {
                    ready.wait(lock, available);
                }
                if (!head) return;
                request = head;
                head = head->next;
                if (!head) tail = nullptr;
            }
            auto *previous = peer;
            peer = &request->reply;
            try { request->work(); }
            catch (...) { request->failure = std::current_exception(); }
            peer = previous;
            request->reply.close();
        }
    }
};

struct Owner {
    Mailbox queue;
    std::thread thread;
    Owner() : thread([this] {
        owner_thread = true;
        // Preserve initialization owned by an external embedder.
        const bool initialized_here = !JS_IsInitialized() && JS_Init();
        queue.serve();
        if (initialized_here) JS_ShutDown();
        SDL_CleanupTLS();
    }) {}
    ~Owner() {
        queue.close();
        thread.join();
    }
};

void request(Mailbox &destination, const std::function<void()> &work) {
    Mailbox reply;
    Request item{work, reply};
    destination.submit(item);
    reply.serve();
    if (item.failure) std::rethrow_exception(item.failure);
}
}

bool is_owner() { return owner_thread; }
bool servicing_host() { return !owner_thread && peer; }

void on_owner(const std::function<void()> &work) {
    if (owner_thread) { work(); return; }
    if (peer) { request(*peer, work); return; }
    static Owner owner;
    request(owner.queue, work);
}

void on_host(const std::function<void()> &work) {
    if (!owner_thread) { work(); return; }
    request(*peer, work);
}
}
