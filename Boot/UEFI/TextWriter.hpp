#pragma once

#include <Boot/UEFI/UEFI.hpp>

namespace Zos::Boot {
    class TextWriter final {
    public:
        using DebugSink = void(*)(char) noexcept;

        explicit TextWriter(UEFI::SystemTable& st, DebugSink sink = WriteDebugChar) noexcept
            : m_ConsoleOutput(st.ConsoleOutput), m_DebugSink(sink) {}

        void Write(const char* msg) noexcept {
            while (*msg != '\0') {
                WriteChar(*msg);
                msg++;
            }
        }

        void WriteLine(const char* msg) noexcept {
            Write(msg);
            WriteChar('\n');
        }

        void WriteDecimal(UEFI::Uint64 value) noexcept {
            char buffer[21];
            UEFI::UintN position = sizeof(buffer);

            do {
                const auto digit = static_cast<UEFI::Uint8>(value % 10);
                buffer[--position] = static_cast<char>('0' + digit);
                value /= 10;
            } while (value != 0);

            while (position < sizeof(buffer)) {
                WriteChar(buffer[position]);
                ++position;
            }
        }

        void DisableConsole() noexcept {
            m_ConsoleOutput = nullptr;
        }

        void WriteHex(UEFI::Uint64 value) noexcept {
            static constexpr char HexDigits[] = "0123456789ABCDEF";
            Write("0x");

            bool emitted_digit = false;
            for (int shift = 60; shift >= 0; shift -= 4) {
                const auto digit = static_cast<UEFI::Uint8>((value >> shift) & 0xF);
                if (digit != 0 || emitted_digit || shift == 0) {
                    WriteChar(HexDigits[digit]);
                    emitted_digit = true;
                }
            }
        }

        UEFI::Status ReportLoadFailure(const char* reason) noexcept {
            Write("[zOS/Boot] ERROR: Loaded kernel verification failed: ");
            Write(reason);
            WriteLine(".");
            return UEFI::LoadError;
        }


        UEFI::Status ReportFailure(const char* operation, UEFI::Status status) noexcept {
            Write("[zOS/Boot] ERROR: Failed to ");
            Write(operation);
            Write(" (status ");
            WriteHex(status);
            WriteLine(").");
            return status;
        }

        UEFI::Status ReportValidationFailure(const char* reason) noexcept {
            Write("[zOS/Boot] ERROR: Kernel validation failed: ");
            Write(reason);
            WriteLine(".");
            return UEFI::LoadError;
        }

    private:
        static void WriteDebugChar(char value) noexcept {
            constexpr unsigned short DebugPort = 0xE9;
            __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(DebugPort));
        }

        void WriteConsoleChar(char value) noexcept {
            if (m_ConsoleOutput == nullptr || m_ConsoleOutput->OutputString == nullptr)
                return;

            UEFI::Char16 character[2]{ static_cast<UEFI::Char16>(static_cast<unsigned char>(value)), u'\0' };
            m_ConsoleOutput->OutputString(m_ConsoleOutput, character);
        }

        void WriteChar(char value) noexcept {
            if (m_DebugSink != nullptr) m_DebugSink(value);

            if (value == '\n')
                WriteConsoleChar('\r');
            WriteConsoleChar(value);
        }

        UEFI::SimpleTextOutputProtocol* m_ConsoleOutput;
        DebugSink m_DebugSink;
    };

}
