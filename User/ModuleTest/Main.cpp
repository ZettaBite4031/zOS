extern "C" unsigned long long ZosMathAdd(unsigned long long left, unsigned long long right) noexcept;

int main() noexcept {
    return ZosMathAdd(19, 23) == 42 ? 0 : 1;
}
