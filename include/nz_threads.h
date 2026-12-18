// Starting a thread without letting the failure end the program.
//
// Under an address-space limit (`ulimit -v`) or a thread limit the system can
// refuse a new thread; std::thread then throws std::system_error, which nobody
// caught: `a` of a 400 MB file under a 1 GB limit ended in "terminate called
// ... Resource temporarily unavailable" and an empty archive, where the
// original compresses it. Every pool here pulls its work from a shared counter,
// so a pool that got fewer threads (or none, with the caller then doing the
// work itself) still does all of it, only slower.
#pragma once

#include <cstddef>
#include <exception>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace nzr {

template <class F>
inline bool TrySpawn(std::vector<std::thread>& pool, F&& fn) {
    try {
        pool.emplace_back(std::forward<F>(fn));
        return true;
    } catch (const std::system_error&) {
        return false;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

// A set of threads whose failures do not end the program. Spawn() starts one
// (false when the system will not give it, see above); an exception a thread
// throws is kept instead of reaching std::terminate -- a BWT worker that ran out
// of memory under a 700 MB limit aborted the whole program after it had printed
// "Out of memory!" -- and Join() rethrows the first one once every thread has
// finished. The destructor joins too, so a throw in the caller's own share of
// the work does not leave a joinable thread behind (also std::terminate).
class ThreadGroup {
public:
    ThreadGroup() = default;
    ThreadGroup(const ThreadGroup&) = delete;
    ThreadGroup& operator=(const ThreadGroup&) = delete;
    ~ThreadGroup() { JoinAll(); }

    template <class F>
    bool Spawn(F&& fn) {
        return TrySpawn(threads_, [this, f = std::forward<F>(fn)]() mutable {
            try {
                f();
            } catch (...) {
                std::lock_guard<std::mutex> lk(mu_);
                if (!err_) err_ = std::current_exception();
            }
        });
    }
    std::size_t size() const { return threads_.size(); }
    bool empty() const { return threads_.empty(); }
    void Join() {
        JoinAll();
        std::exception_ptr e;
        {
            std::lock_guard<std::mutex> lk(mu_);
            e = err_;
            err_ = nullptr;
        }
        if (e) std::rethrow_exception(e);
    }

private:
    void JoinAll() {
        for (std::thread& t : threads_) if (t.joinable()) t.join();
        threads_.clear();
    }
    std::vector<std::thread> threads_;
    std::mutex mu_;
    std::exception_ptr err_;
};

// Process-wide settings that keep the address space close to what is used.
// glibc gives each thread that allocates its own malloc arena, reserved 64 MiB
// at a time: with 16 to 48 threads that was 1.0 to 3.7 GB of reservation on top
// of the real allocations (`a -co` of 400 MB: 5.3 GB of address space, the
// original 0.56 GB), and it is what an address-space limit counts. Four arenas
// measured the same speed. And a 2 MiB default stack for new threads (see the
// .cpp). Call once, before any thread starts.
void ConfigureProcessMemory();

}  // namespace nzr
