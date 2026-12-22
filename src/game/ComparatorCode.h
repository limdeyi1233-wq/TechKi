#pragma once
// 比较器方块实体把输出信号放在哪：各个版本不一样（1.21.130 +0x88 …… 1.26.71 +0xe4），从它的 load() 里读出来。

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace lamium::game {

/**
 * ComparatorBlockActor::load(…) 读完标签，最后把 "OutputSignal" 存进自己，整个函数只有这一处往 this 里写 32 位数：
 *   mov xT, x0          this 留在 xT
 *   …
 *   str wN, [xT, #偏移]
 * 1.26.33 及更早 getInt 内联在里面，后面的寄存器不同，但也是这个样子。不是正好一处就不认（返回空，不读）。
 * code：load() 开头的机器码，要包含到第一条 ret。
 */
inline std::optional<std::size_t> comparatorSignalOffset(std::span<const std::uint32_t> code) {
  constexpr std::uint32_t kNone = 32, kRet = 0xD65F03C0u;
  std::uint32_t self = kNone;
  std::optional<std::size_t> off;
  for (const auto w : code) {
    if (w == kRet) return off && *off >= 0x40 && *off < 0x400 ? off : std::nullopt;
    if (self == kNone) {
      if ((w & 0xFFFFFFE0u) == 0xAA0003E0u) self = w & 31u; // mov xT, x0
    } else if ((w & 0xFFC003E0u) == (0xB9000000u | self << 5)) { // str wN, [xT, #imm]
      if (off) return std::nullopt;
      off = std::size_t(w >> 10 & 0xFFFu) * 4;
    }
  }
  return std::nullopt;
}

} // namespace lamium::game
