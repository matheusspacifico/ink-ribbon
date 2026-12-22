// A ring of the most recently entered recompiled functions, printed when the
// process dies. Filled by TRACE_ENTRY() (src/include/trace.h) when the
// build has RE2_TRACE on.
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <execinfo.h>
#include <exception>
#include <initializer_list>
#include <unistd.h>

#include "re2.hpp"
#include "trace.h"

namespace {
constexpr unsigned RING = 64;
constexpr int MAX_THREADS = 32;
struct Entry {
    const char* name;
    int thread;
};
Entry ring[RING];
// Last function each game thread entered, by OSThread id.
const char* last_by_thread[MAX_THREADS];
thread_local int tls_thread = -1;
// Host thread of each game thread, for print_thread_stacks.
pthread_t host_thread[MAX_THREADS];
bool host_thread_known[MAX_THREADS];
std::atomic<bool> stack_printed{ false };

void on_stack_request(int) {
    void* frames[40];
    int n = backtrace(frames, 40);
    fprintf(stderr, "host stack of game thread %d:\n", tls_thread);
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    stack_printed.store(true);
}
std::atomic<unsigned> ring_pos{ 0 };
std::atomic<unsigned long long> entered{ 0 };

void on_fatal_signal(int sig) {
    // Not async-signal-safe, but the process is ending and the report is
    // the only reason this handler exists.
    fprintf(stderr, "\n*** fatal signal %d (%s)\n", sig, strsignal(sig));
    if (sig != SIGABRT) {
        void* frames[48];
        int n = backtrace(frames, 48);
        fprintf(stderr, "host stack:\n");
        backtrace_symbols_fd(frames, n, STDERR_FILENO);
    }
    re2::print_trace();
    signal(sig, SIG_DFL);
    raise(sig);
}
} // namespace

#if RE2_TRACE
extern "C" void re2_trace_enter(const char* name) {
    int t = tls_thread;
    ring[ring_pos.fetch_add(1, std::memory_order_relaxed) % RING] = { name, t };
    if (t >= 0 && t < MAX_THREADS) {
        last_by_thread[t] = name;
    }
    entered.fetch_add(1, std::memory_order_relaxed);
}
#endif

void re2::set_trace_thread(int id) {
    tls_thread = id;
    if (id >= 0 && id < MAX_THREADS) {
        host_thread[id] = pthread_self();
        host_thread_known[id] = true;
    }
}

int re2::trace_thread() { return tls_thread; }

// Asks every game thread, one at a time, to print where it is. A thread
// that is blocked shows the runtime call it is blocked in and the
// recompiled functions that led there.
void re2::print_thread_stacks() {
    signal(SIGUSR2, on_stack_request);
    for (int t = 0; t < MAX_THREADS; t++) {
        if (!host_thread_known[t]) {
            continue;
        }
        stack_printed.store(false);
        if (pthread_kill(host_thread[t], SIGUSR2) != 0) {
            continue;       // the thread has ended
        }
        for (int i = 0; i < 200 && !stack_printed.load(); i++) {
            usleep(1000);
        }
    }
}

void re2::print_trace() {
    unsigned pos = ring_pos.load();
    fprintf(stderr, "recompiled functions entered: %llu; most recent last:\n", entered.load());
    for (unsigned i = 0; i < RING; i++) {
        const Entry& e = ring[(pos + i) % RING];
        if (e.name != nullptr) {
            fprintf(stderr, "  [thread %d] %s\n", e.thread, e.name);
        }
    }
    fprintf(stderr, "last function entered by each game thread (-1 is the start-up thread):\n");
    for (int t = 0; t < MAX_THREADS; t++) {
        if (last_by_thread[t] != nullptr) {
            fprintf(stderr, "  thread %d: %s\n", t, last_by_thread[t]);
        }
    }
    fflush(stderr);
}

namespace {
void on_terminate() {
    if (std::exception_ptr e = std::current_exception()) {
        try {
            std::rethrow_exception(e);
        }
        catch (const std::exception& ex) {
            fprintf(stderr, "\n*** uncaught exception: %s\n", ex.what());
        }
        catch (...) {
            fprintf(stderr, "\n*** uncaught exception of unknown type\n");
        }
    }
    // No handler was found, so the stack of the throwing thread is intact.
    void* frames[48];
    int n = backtrace(frames, 48);
    fprintf(stderr, "host stack of the throwing thread:\n");
    backtrace_symbols_fd(frames, n, STDERR_FILENO);
    std::abort();
}
} // namespace

void re2::install_crash_report() {
    std::set_terminate(on_terminate);
    for (int sig : { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT }) {
        signal(sig, on_fatal_signal);
    }
}
