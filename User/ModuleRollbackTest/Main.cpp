extern "C" unsigned long long ZosMathAdd(unsigned long long left, unsigned long long right) noexcept;
extern "C" unsigned long long ZosMissingValue() noexcept;

int main() noexcept {
    return static_cast<int>(ZosMathAdd(1, 1) + ZosMissingValue());
}
