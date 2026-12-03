#include "jotson/detail/structural_index.hpp"

#include <cstddef>
#include <cstdint>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define JOTSON_STRUCTURAL_NEON 1
#else
#define JOTSON_STRUCTURAL_NEON 0
#endif

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || \
    defined(_M_IX86)
#include <immintrin.h>
#define JOTSON_STRUCTURAL_X86 1
#else
#define JOTSON_STRUCTURAL_X86 0
#endif

#if JOTSON_STRUCTURAL_X86 && (defined(__GNUC__) || defined(__clang__))
#define JOTSON_STRUCTURAL_AVX2_TARGET 1
#else
#define JOTSON_STRUCTURAL_AVX2_TARGET 0
#endif

// MSVC 32 位在未开启 /arch:SSE2 时无法编译 SSE2 intrinsics；x64 始终可用。
#if JOTSON_STRUCTURAL_X86 && \
    (!defined(_MSC_VER) || defined(_M_X64) || \
     (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#define JOTSON_STRUCTURAL_SSE2 1
#else
#define JOTSON_STRUCTURAL_SSE2 0
#endif

#if defined(_MSC_VER)
#define JOTSON_ALWAYS_INLINE __forceinline
#elif defined(__GNUC__) || defined(__clang__)
#define JOTSON_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define JOTSON_ALWAYS_INLINE inline
#endif

namespace jotson {
namespace detail {
namespace {

constexpr std::uint64_t kOddBits = 0xAAAAAAAAAAAAAAAAULL;

std::uint64_t prefix_xor(std::uint64_t bits) {
  bits ^= bits << 1;
  bits ^= bits << 2;
  bits ^= bits << 4;
  bits ^= bits << 8;
  bits ^= bits << 16;
  bits ^= bits << 32;
  return bits;
}

// 判断每个反斜杠后面被转义的字符；支持跨 64 字节块。
// 用减法传播奇偶游程，避免逐字符扫描。
class EscapeScanner {
 public:
  std::uint64_t next(std::uint64_t backslash) {
    if (backslash == 0) {
      const std::uint64_t escaped = next_is_escaped_;
      next_is_escaped_ = 0;
      return escaped;
    }

    const std::uint64_t potential = backslash & ~next_is_escaped_;
    const std::uint64_t escape_and_terminal = terminal_codes(potential);
    const std::uint64_t escaped =
        escape_and_terminal ^ (backslash | next_is_escaped_);
    const std::uint64_t escape = escape_and_terminal & backslash;
    next_is_escaped_ = escape >> 63;
    return escaped;
  }

 private:
  static std::uint64_t terminal_codes(std::uint64_t potential) {
    const std::uint64_t maybe_escaped = potential << 1;
    const std::uint64_t maybe_escaped_and_odd = maybe_escaped | kOddBits;
    const std::uint64_t even_series_codes_and_odd =
        maybe_escaped_and_odd - potential;
    return even_series_codes_and_odd ^ kOddBits;
  }

  std::uint64_t next_is_escaped_ = 0;
};

struct BlockBits {
  std::uint64_t quote = 0;
  std::uint64_t backslash = 0;
  std::uint64_t structural = 0;
  std::uint64_t containers = 0;
};

struct IndexState {
  EscapeScanner escape;
  std::uint64_t prev_in_string = 0;

  JOTSON_ALWAYS_INLINE void add_block(const BlockBits& bits,
                                      std::size_t block,
                                      StructuralIndex& index) {
    const std::uint64_t escaped = escape.next(bits.backslash);
    const std::uint64_t real_quotes = bits.quote & ~escaped;
    const std::uint64_t in_string =
        prefix_xor(real_quotes) ^ prev_in_string;
    prev_in_string = (in_string >> 63) != 0 ? ~0ULL : 0ULL;
    index.events[block] = (bits.structural & ~in_string) | real_quotes;
    index.containers[block] = bits.containers & ~in_string;
  }
};

#if JOTSON_STRUCTURAL_NEON

JOTSON_ALWAYS_INLINE std::uint64_t movemask16(uint8x16_t value) {
  const uint8x16_t bit_mask = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40,
                                    0x80, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20,
                                    0x40, 0x80};
  const uint8x16_t bits = vandq_u8(value, bit_mask);
  uint8x16_t sums = vpaddq_u8(bits, bits);
  sums = vpaddq_u8(sums, sums);
  sums = vpaddq_u8(sums, sums);
  return vgetq_lane_u16(vreinterpretq_u16_u8(sums), 0);
}

void build_neon(std::string_view input, StructuralIndex& index) {
  IndexState state;
  const std::size_t size = input.size();
  const auto* data = reinterpret_cast<const std::uint8_t*>(input.data());
  const uint8x16_t quote_char = vdupq_n_u8('"');
  const uint8x16_t backslash_char = vdupq_n_u8('\\');
  const uint8x16_t open_brace = vdupq_n_u8('{');
  const uint8x16_t close_brace = vdupq_n_u8('}');
  const uint8x16_t open_bracket = vdupq_n_u8('[');
  const uint8x16_t close_bracket = vdupq_n_u8(']');
  const uint8x16_t comma = vdupq_n_u8(',');
  const uint8x16_t colon = vdupq_n_u8(':');

  std::size_t base = 0;
  std::size_t block = 0;
  while (base + 64 <= size) {
    BlockBits bits;
    for (int part = 0; part < 4; ++part) {
      const uint8x16_t chunk =
          vld1q_u8(data + base + static_cast<std::size_t>(part) * 16);
      const std::uint64_t shift = static_cast<std::uint64_t>(part) * 16;
      bits.quote |= movemask16(vceqq_u8(chunk, quote_char)) << shift;
      bits.backslash |= movemask16(vceqq_u8(chunk, backslash_char)) << shift;

      uint8x16_t containers =
          vorrq_u8(vceqq_u8(chunk, open_brace), vceqq_u8(chunk, close_brace));
      containers = vorrq_u8(containers, vceqq_u8(chunk, open_bracket));
      containers = vorrq_u8(containers, vceqq_u8(chunk, close_bracket));
      bits.containers |= movemask16(containers) << shift;
      uint8x16_t structural = vorrq_u8(containers, vceqq_u8(chunk, comma));
      structural = vorrq_u8(structural, vceqq_u8(chunk, colon));
      bits.structural |= movemask16(structural) << shift;
    }
    state.add_block(bits, block, index);
    base += 64;
    ++block;
  }

  if (base < size) {
    BlockBits bits;
    for (std::size_t i = base; i < size; ++i) {
      const std::uint64_t bit = 1ULL << (i - base);
      const char c = input[i];
      if (c == '"') bits.quote |= bit;
      if (c == '\\') bits.backslash |= bit;
      if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' ||
          c == ':') {
        bits.structural |= bit;
      }
      if (c == '{' || c == '}' || c == '[' || c == ']') {
        bits.containers |= bit;
      }
    }
    state.add_block(bits, block, index);
  }

}

#endif  // JOTSON_STRUCTURAL_NEON

#if JOTSON_STRUCTURAL_AVX2_TARGET

__attribute__((target("avx2"))) void build_avx2(std::string_view input,
                                               StructuralIndex& index) {
  IndexState state;
  const std::size_t size = input.size();
  const auto* data = reinterpret_cast<const std::uint8_t*>(input.data());
  const __m256i quote_char = _mm256_set1_epi8('"');
  const __m256i backslash_char = _mm256_set1_epi8('\\');
  const __m256i open_brace = _mm256_set1_epi8('{');
  const __m256i close_brace = _mm256_set1_epi8('}');
  const __m256i open_bracket = _mm256_set1_epi8('[');
  const __m256i close_bracket = _mm256_set1_epi8(']');
  const __m256i comma = _mm256_set1_epi8(',');
  const __m256i colon = _mm256_set1_epi8(':');

  std::size_t base = 0;
  std::size_t block = 0;
  while (base + 64 <= size) {
    BlockBits bits;
    for (int part = 0; part < 2; ++part) {
      const __m256i chunk = _mm256_loadu_si256(
          reinterpret_cast<const __m256i*>(data + base +
                                           static_cast<std::size_t>(part) *
                                               32));
      const std::uint64_t shift = static_cast<std::uint64_t>(part) * 32;
      bits.quote |= static_cast<std::uint64_t>(
                        _mm256_movemask_epi8(
                            _mm256_cmpeq_epi8(chunk, quote_char)))
                    << shift;
      bits.backslash |= static_cast<std::uint64_t>(
                            _mm256_movemask_epi8(_mm256_cmpeq_epi8(
                                chunk, backslash_char)))
                        << shift;

      __m256i containers = _mm256_or_si256(
          _mm256_cmpeq_epi8(chunk, open_brace),
          _mm256_cmpeq_epi8(chunk, close_brace));
      containers = _mm256_or_si256(containers,
                                   _mm256_cmpeq_epi8(chunk, open_bracket));
      containers = _mm256_or_si256(containers,
                                   _mm256_cmpeq_epi8(chunk, close_bracket));
      bits.containers |= static_cast<std::uint64_t>(
                             _mm256_movemask_epi8(containers))
                         << shift;
      __m256i structural =
          _mm256_or_si256(containers, _mm256_cmpeq_epi8(chunk, comma));
      structural =
          _mm256_or_si256(structural, _mm256_cmpeq_epi8(chunk, colon));
      bits.structural |= static_cast<std::uint64_t>(
                             _mm256_movemask_epi8(structural))
                         << shift;
    }
    state.add_block(bits, block, index);
    base += 64;
    ++block;
  }

  if (base < size) {
    BlockBits bits;
    for (std::size_t i = base; i < size; ++i) {
      const std::uint64_t bit = 1ULL << (i - base);
      const char c = input[i];
      if (c == '"') bits.quote |= bit;
      if (c == '\\') bits.backslash |= bit;
      if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' ||
          c == ':') {
        bits.structural |= bit;
      }
      if (c == '{' || c == '}' || c == '[' || c == ']') {
        bits.containers |= bit;
      }
    }
    state.add_block(bits, block, index);
  }

}

bool avx2_supported() {
#if defined(__GNUC__) || defined(__clang__)
  return __builtin_cpu_supports("avx2") != 0;
#else
  return false;
#endif
}

#endif  // JOTSON_STRUCTURAL_AVX2_TARGET

#if JOTSON_STRUCTURAL_SSE2

#if (defined(__GNUC__) || defined(__clang__)) && !defined(__x86_64__) && \
    !defined(_M_X64)
#define JOTSON_SSE2_TARGET __attribute__((target("sse2")))
#else
#define JOTSON_SSE2_TARGET
#endif

JOTSON_SSE2_TARGET void build_sse2(std::string_view input,
                                   StructuralIndex& index) {
  IndexState state;
  const std::size_t size = input.size();
  const auto* data = reinterpret_cast<const std::uint8_t*>(input.data());
  const __m128i quote_char = _mm_set1_epi8('"');
  const __m128i backslash_char = _mm_set1_epi8('\\');
  const __m128i open_brace = _mm_set1_epi8('{');
  const __m128i close_brace = _mm_set1_epi8('}');
  const __m128i open_bracket = _mm_set1_epi8('[');
  const __m128i close_bracket = _mm_set1_epi8(']');
  const __m128i comma = _mm_set1_epi8(',');
  const __m128i colon = _mm_set1_epi8(':');

  std::size_t base = 0;
  std::size_t block = 0;
  while (base + 64 <= size) {
    BlockBits bits;
    for (int part = 0; part < 4; ++part) {
      const __m128i chunk = _mm_loadu_si128(
          reinterpret_cast<const __m128i*>(data + base +
                                           static_cast<std::size_t>(part) *
                                               16));
      const std::uint64_t shift = static_cast<std::uint64_t>(part) * 16;
      bits.quote |= static_cast<std::uint64_t>(static_cast<std::uint16_t>(
                        _mm_movemask_epi8(
                            _mm_cmpeq_epi8(chunk, quote_char))))
                    << shift;
      bits.backslash |= static_cast<std::uint64_t>(
                            static_cast<std::uint16_t>(_mm_movemask_epi8(
                                _mm_cmpeq_epi8(chunk, backslash_char))))
                        << shift;

      __m128i containers = _mm_or_si128(_mm_cmpeq_epi8(chunk, open_brace),
                                        _mm_cmpeq_epi8(chunk, close_brace));
      containers =
          _mm_or_si128(containers, _mm_cmpeq_epi8(chunk, open_bracket));
      containers =
          _mm_or_si128(containers, _mm_cmpeq_epi8(chunk, close_bracket));
      bits.containers |= static_cast<std::uint64_t>(
                             static_cast<std::uint16_t>(
                                 _mm_movemask_epi8(containers)))
                         << shift;
      __m128i structural =
          _mm_or_si128(containers, _mm_cmpeq_epi8(chunk, comma));
      structural = _mm_or_si128(structural, _mm_cmpeq_epi8(chunk, colon));
      bits.structural |= static_cast<std::uint64_t>(
                             static_cast<std::uint16_t>(
                                 _mm_movemask_epi8(structural)))
                         << shift;
    }
    state.add_block(bits, block, index);
    base += 64;
    ++block;
  }

  if (base < size) {
    BlockBits bits;
    for (std::size_t i = base; i < size; ++i) {
      const std::uint64_t bit = 1ULL << (i - base);
      const char c = input[i];
      if (c == '"') bits.quote |= bit;
      if (c == '\\') bits.backslash |= bit;
      if (c == '{' || c == '}' || c == '[' || c == ']' || c == ',' ||
          c == ':') {
        bits.structural |= bit;
      }
      if (c == '{' || c == '}' || c == '[' || c == ']') {
        bits.containers |= bit;
      }
    }
    state.add_block(bits, block, index);
  }

}

bool sse2_supported() {
#if defined(__x86_64__) || defined(_M_X64)
  return true;
#elif defined(__GNUC__) || defined(__clang__)
  return __builtin_cpu_supports("sse2") != 0;
#elif defined(_MSC_VER)
#if defined(_M_IX86_FP) && _M_IX86_FP >= 2
  return true;
#else
  return false;
#endif
#else
  return false;
#endif
}

#endif  // JOTSON_STRUCTURAL_SSE2

}  // namespace

bool structural_index_simd_available() {
#if JOTSON_STRUCTURAL_NEON
  return true;
#elif JOTSON_STRUCTURAL_AVX2_TARGET
  return avx2_supported() || sse2_supported();
#elif JOTSON_STRUCTURAL_SSE2
  return sse2_supported();
#else
  return false;
#endif
}

bool build_structural_index(std::string_view input, StructuralIndex& index) {
  if (!structural_index_simd_available()) {
    return false;
  }
  if (input.size() > static_cast<std::size_t>(-1) - 64) {
    return false;
  }
  const std::size_t blocks = (input.size() + 63) / 64;
  index.events.assign(blocks, 0);
  index.containers.assign(blocks, 0);

#if JOTSON_STRUCTURAL_NEON
  build_neon(input, index);
#elif JOTSON_STRUCTURAL_AVX2_TARGET
  if (avx2_supported()) {
    build_avx2(input, index);
  } else {
    build_sse2(input, index);
  }
#elif JOTSON_STRUCTURAL_SSE2
  build_sse2(input, index);
#endif

  return true;
}

}  // namespace detail
}  // namespace jotson
