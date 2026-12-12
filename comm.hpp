#pragma once
// Cliente do driver para Marvel Rivals — espelho do protocolo driver/common.h.
// Independente do rage (namespace proprio, log proprio). Alvo: Marvel-Win64-Shipping.exe.
#include <windows.h>
#include <tlhelp32.h>
#include <winioctl.h>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <string>
#include <atomic>

#define MAGIC_CODE 0x7E1B8C4A
#define IOCTL_CS2T_COMMAND CTL_CODE(FILE_DEVICE_SOUND, 0x814, METHOD_BUFFERED, FILE_ANY_ACCESS)

typedef enum _COMMAND_CODE {
    CMD_INIT = 1, CMD_GET_BASE, CMD_READ_MEM, CMD_WRITE_MEM,
    CMD_GET_SHARED_MEMORY, CMD_GET_PROTECTION_STATUS,
    CMD_MOUSE_MOVE, CMD_MOUSE_CLICK, CMD_KEY_PRESS
} COMMAND_CODE;

typedef struct _MEMORY_COMMAND {
    ULONG magic;
    COMMAND_CODE code;
    ULONG process_id;
    ULONGLONG address;
    ULONGLONG buffer;
    SIZE_T size;
    ULONGLONG result;
} MEMORY_COMMAND;

static_assert(sizeof(MEMORY_COMMAND) == 48, "layout diverge do driver");

namespace mrv {
    // log simples com tag, stdout + arquivo
    void logf(const char* tag, const char* fmt, ...);
    std::string hex64(uint64_t v);

    namespace comm {
        inline HANDLE driver_handle = INVALID_HANDLE_VALUE;
        inline int process_id = 0;
        inline uintptr_t base_address = 0;
        inline const wchar_t* target_process_name = L"Marvel-Win64-Shipping.exe";
        inline std::atomic<unsigned long long> stat_reads{ 0 };
        inline std::atomic<unsigned long long> stat_read_fail{ 0 };

        bool find_driver();
        void disconnect();                  // fecha o handle e libera o canal p/ outro menu
        bool target_alive();                // pid alvo ainda existe? (sem IOCTL)
        INT32 get_process_id(LPCTSTR process_name);
        uintptr_t get_base();
        bool read_memory(PVOID address, PVOID buffer, DWORD size);
        bool write_memory(PVOID address, PVOID buffer, DWORD size);
        // mouse steering via driver (CMD_MOUSE_MOVE) — usado pelo aimbot
        bool mouse_move(int dx, int dy);
        // clique via driver (CMD_MOUSE_CLICK) — triggerbot/ADS. buttonFlags:
        // 0x0001=LEFT_DOWN 0x0002=LEFT_UP 0x0004=RIGHT_DOWN 0x0008=RIGHT_UP
        bool mouse_click(unsigned short buttonFlags);

        inline bool is_valid(uint64_t address) {
            return address >= 0x10000 && address <= 0x7FFFFFFFFFFF;
        }
        template<typename T>
        inline bool try_read(uintptr_t address, T& out) {
            out = {};
            if (!is_valid(address)) return false;
            const bool ok = read_memory((PVOID)address, &out, sizeof(T));
            ++stat_reads;
            if (!ok) { ++stat_read_fail; out = {}; return false; }
            return true;
        }
        template<typename T>
        inline T read(uintptr_t address) {
            T v{}; try_read<T>(address, v); return v;
        }
        // Leitura bruta de buffer. MEDIDO: o driver aceita size ate 0x200 e devolve
        // STATUS_SUCCESS com buffer ZERADO acima disso -- entao pedacos maiores sao
        // fatiados aqui, senao todo chamador lee silencio em vez de erro.
        inline bool read_buf(uintptr_t address, void* buf, DWORD size) {
            if (!is_valid(address) || !buf || !size) return false;
            unsigned char* d = reinterpret_cast<unsigned char*>(buf);
            for (DWORD got = 0; got < size; )
            {
                const DWORD take = (size - got < 0x200) ? (size - got) : 0x200;
                memset(d + got, 0, take);
                const bool ok = read_memory((PVOID)(address + got), d + got, take);
                ++stat_reads;
                if (!ok) { ++stat_read_fail; memset(d + got, 0, size - got); return false; }
                got += take;
            }
            return true;
        }
        // Escrita bruta — mesma limitacao de 0x200 por chamada
        inline bool write_buf(uintptr_t address, const void* buf, DWORD size) {
            if (!is_valid(address) || !buf || !size) return false;
            const unsigned char* s = reinterpret_cast<const unsigned char*>(buf);
            for (DWORD sent = 0; sent < size; )
            {
                const DWORD take = (size - sent < 0x200) ? (size - sent) : 0x200;
                if (!write_memory((PVOID)(address + sent), (PVOID)(s + sent), take)) return false;
                sent += take;
            }
            return true;
        }
        template<typename T>
        inline bool try_write(uintptr_t address, const T& value) {
            if (!is_valid(address)) return false;
            return write_memory((PVOID)address, (PVOID)&value, sizeof(T));
        }
    }
}
