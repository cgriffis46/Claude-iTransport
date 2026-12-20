#pragma once
// Force-included into ZXing-C++ on the Coral build only (CMakeLists.txt).
//
// Arm's GCC for bare metal (9-2020-q2, Coral's) has no threads in libstdc++
// ("Thread model: single", no _GLIBCXX_HAS_GTHREADS), so <mutex> declares no
// std::once_flag or std::call_once. ZXing-C++ 2.3 uses them in one place,
// BinaryBitmap.cpp, to make a picture's binarised matrix once, lazily. A
// BinaryBitmap lives inside one ReadBarcodes() call, made and used by the
// one task that decodes, so a plain flag does the same job here. Not for a
// BinaryBitmap shared between tasks (nothing in iVision does that).
#include <cstddef>   // brings in <bits/c++config.h>, which says whether gthreads exist
#include <utility>

#if !defined(_GLIBCXX_HAS_GTHREADS)
namespace std {
struct once_flag {
    constexpr once_flag() noexcept = default;
    once_flag(const once_flag&) = delete;
    once_flag& operator=(const once_flag&) = delete;
    bool done = false;
};

template <class F, class... Args>
void call_once(once_flag& flag, F&& f, Args&&... args) {
    if (flag.done) return;
    std::forward<F>(f)(std::forward<Args>(args)...);
    flag.done = true;   // only once it returned: a throw leaves it to be tried again, as the standard says
}
}  // namespace std
#endif
