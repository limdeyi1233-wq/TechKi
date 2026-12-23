// 换掉虚表里的一格：只影响那一个类，两三条指令、内联钩子放不下的小函数也能换。
#pragma once

#include <cerrno>
#include <cstdint>

#include <sys/mman.h>
#include <unistd.h>

namespace lamium::game {

/**
 * 往虚表的一格里写新的函数地址；写成返回 0，不然是 errno。
 *
 * 不用 SDK 的 writeBytes：它把页改成 RWX，而虚表在 .data.rel.ro（文件映射），安卓不许普通应用把改过的文件映射页设成
 * 可执行（SELinux execmod），真机上一个都写不进。虚表只要可写：改成 R+W，写完改回只读。
 */
inline int writeVtableSlot(std::uintptr_t slotAddr, std::uintptr_t function) {
  const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
  const std::uintptr_t start = slotAddr & ~(page - 1);
  const std::size_t len = ((slotAddr + 8 + page - 1) & ~(page - 1)) - start;
  if (mprotect(reinterpret_cast<void *>(start), len, PROT_READ | PROT_WRITE) != 0) return errno;
  __atomic_store_n(reinterpret_cast<std::uintptr_t *>(slotAddr), function, __ATOMIC_RELEASE);
  mprotect(reinterpret_cast<void *>(start), len, PROT_READ);
  return 0;
}

} // namespace lamium::game
