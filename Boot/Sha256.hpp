#pragma once

#include <Boot/Protocol.hpp>

namespace Zos::Boot {
    namespace SHA256 {
        inline constexpr Uint64 DigestSize{ 32 };

        namespace Detail {
            inline constexpr Uint32 Constants[64]{
                0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
                0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
                0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
                0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
                0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
                0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
                0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
                0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2,
            };

            [[nodiscard]] constexpr Uint32 Rotate(Uint32 value, Uint32 count) noexcept {
                return (value >> count) | (value << (32 - count));
            }

            inline void Compress(Uint32 (&state)[8], const Uint8* block) noexcept {
                Uint32 words[64];
                for (Uint32 i = 0; i < 16; i++) {
                    const auto* bytes = block + i * 4;
                    words[i] = (static_cast<Uint32>(bytes[0]) << 24) | (static_cast<Uint32>(bytes[1]) << 16) |
                        (static_cast<Uint32>(bytes[2]) << 8) | bytes[3];
                }
                for (Uint32 i = 16; i < 64; i++) {
                    const Uint32 a = words[i - 15], b = words[i - 2];
                    const Uint32 s0 = Rotate(a, 7) ^ Rotate(a, 18) ^ (a >> 3);
                    const Uint32 s1 = Rotate(b, 17) ^ Rotate(b, 19) ^ (b >> 10);
                    words[i] = words[i - 16] + s0 + words[i - 7] + s1;
                }

                Uint32 a = state[0], b = state[1], c = state[2], d = state[3];
                Uint32 e = state[4], f = state[5], g = state[6], h = state[7];
                for (Uint32 i = 0; i < 64; i++) {
                    const Uint32 s1 = Rotate(e, 6) ^ Rotate(e, 11) ^ Rotate(e, 25);
                    const Uint32 choose = (e & f) ^ (~e & g);
                    const Uint32 t1 = h + s1 + choose + Constants[i] + words[i];
                    const Uint32 s0 = Rotate(a, 2) ^ Rotate(a, 13) ^ Rotate(a, 22);
                    const Uint32 majority = (a & b) ^ (a & c) ^ (b & c);
                    const Uint32 t2 = s0 + majority;
                    h = g; g = f; f = e; e = d + t1;
                    d = c; c = b; b = a; a = t1 + t2;
                }
                state[0] += a; state[1] += b; state[2] += c; state[3] += d;
                state[4] += e; state[5] += f; state[6] += g; state[7] += h;
            }
        }

        // SHA-256 as specified by FIPS 180-4. The caller bounds the input size.
        inline void Hash(const Uint8* data, Uint64 size, Uint8 (&digest)[DigestSize]) noexcept {
            Uint32 state[8]{ 0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };
            const Uint64 bit_length = size * 8;
            while (size >= 64) {
                Detail::Compress(state, data);
                data += 64;
                size -= 64;
            }

            Uint8 block[64];
            for (Uint64 i = 0; i < 64; i++) block[i] = i < size ? data[i] : 0;
            block[size] = 0x80;
            if (size >= 56) {
                Detail::Compress(state, block);
                auto* padding = static_cast<volatile Uint8*>(block);
                for (Uint64 i = 0; i < 64; i++) padding[i] = 0;
            }
            for (Uint32 i = 0; i < 8; i++) block[63 - i] = static_cast<Uint8>(bit_length >> (i * 8));
            Detail::Compress(state, block);

            for (Uint32 i = 0; i < DigestSize; i++) 
                digest[i] = static_cast<Uint8>(state[i / 4] >> (24 - (i % 4) * 8));
        }

        [[nodiscard]] inline bool Matches(const Uint8* data, Uint64 size, const Uint8* expected) noexcept {
            Uint8 digest[DigestSize];
            Hash(data, size, digest);
            Uint8 difference = 0;
            for (Uint64 i = 0; i < DigestSize; i++) difference |= digest[i] ^ expected[i];
            return difference == 0;
        }
    }
}