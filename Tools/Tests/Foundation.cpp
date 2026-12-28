#include <Kernel/Support/Integer.hpp>

using namespace Zos::Kernel;
using namespace Zos::Kernel::Integer;

static_assert(RangeInside(0, 0, 0));
static_assert(RangeInside(MaximumValue, 0, MaximumValue));
static_assert(RangeInside(MaximumValue - 1, 1, MaximumValue));
static_assert(!RangeInside(MaximumValue, 1, MaximumValue));
static_assert(!RangeInside(9, 0, 8));
static_assert(!IsPowerOfTwo(0) && !IsPowerOfTwo(3));
static_assert(IsPowerOfTwo(1) && IsPowerOfTwo(1ULL << 63));

constexpr bool CheckArithmetic() noexcept {
    Uint64 output = 42;
    if (TryAlignUp(1, 0, output) || output != 42) return false;
    if (TryAlignUp(1, 3, output) || output != 42) return false;
    if (TryAlignUp(MaximumValue, 4096, output) || output != 42) return false;
    if (!TryAlignUp(4097, 4096, output) || output != 8192) return false;
    if (!TryAlignUp(MaximumValue, 1, output) || output != MaximumValue) return false;
    if (TryAdd(MaximumValue, 1, output) || output != MaximumValue) return false;
    if (!TryAdd(MaximumValue - 1, 1, output) || output != MaximumValue) return false;
    if (AddSigned(MaximumValue, 1, output) || output != MaximumValue) return false;
    if (!AddSigned(MaximumValue, -1, output) || output != MaximumValue - 1) return false;

    constexpr long long minimum_signed = -9223372036854775807LL - 1;
    if (AddSigned(0, minimum_signed, output) || output != MaximumValue - 1) return false;
    if (!AddSigned(1ULL << 63, minimum_signed, output) || output != 0) return false;
    return AddSigned(0, 0, output) && output == 0;
}

static_assert(CheckArithmetic());

int main() {
    return CheckArithmetic() ? 0 : 1;
}
