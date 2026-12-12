#include "comm.hpp"
#include "../common/driver_link.hpp"
#include <mutex>

static FILE* g_logfile = nullptr;
static std::mutex g_logmtx;

namespace mrv {
    void logf(const char* tag, const char* fmt, ...) {
        std::lock_guard<std::mutex> lk(g_logmtx);
        if (!g_logfile) {
            g_logfile = _wfopen(L"C:\\Users\\pc\\Documents\\mygame\\marvel\\marvel_debug.log", L"w");
        }
        char buf[2048];
        va_list ap; va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        SYSTEMTIME st; GetLocalTime(&st);
        printf("[%02u:%02u:%02u.%03u][%s] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, tag, buf);
        fflush(stdout);
        if (g_logfile) {
            fprintf(g_logfile, "[%02u:%02u:%02u.%03u][%s] %s\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, tag, buf);
            fflush(g_logfile);
        }
    }
    std::string hex64(uint64_t v) {
        char b[32]; snprintf(b, sizeof(b), "0x%llX", (unsigned long long)v);
        return b;
    }
}

// Serializa TODAS as chamadas ao driver (o auto-update em background e o
// ReaderThread podem ler ao mesmo tempo). Segurado so durante um ioctl — o
// pattern scan e 100% disco e nunca passa por aqui.
static std::mutex g_iocmtx;
static bool send_command(MEMORY_COMMAND& cmd) {
    if (mrv::comm::driver_handle == INVALID_HANDLE_VALUE) return false;
    DWORD returned = 0;
    std::lock_guard<std::mutex> lk(g_iocmtx);
    const BOOL ok = DeviceIoControl(mrv::comm::driver_handle, IOCTL_CS2T_COMMAND,
        &cmd, sizeof(cmd), &cmd, sizeof(cmd), &returned, nullptr);
    return ok && returned >= sizeof(MEMORY_COMMAND);
}

static inline bool nt_success(ULONGLONG result) { return (LONG)result >= 0; }

static void drv_link_log(int level, const char* msg) {
    (void)level;
    mrv::logf("DRIVER", "%s", msg);
}

static drvlink::Options drv_link_opts() {
    drvlink::Options o;
    o.magic = MAGIC_CODE;
    o.ioctl = IOCTL_CS2T_COMMAND;
    o.log = drv_link_log;
    return o;
}

bool mrv::comm::find_driver() {
    if (driver_handle != INVALID_HANDLE_VALUE) return true;
    drvlink::Options o = drv_link_opts();
    HANDLE h = INVALID_HANDLE_VALUE;
    if (drvlink::connect_once(o, &h) != drvlink::kConnected) return false;
    driver_handle = h;
    return true;
}

void mrv::comm::disconnect() {
    drvlink::Options o = drv_link_opts();
    if (driver_handle != INVALID_HANDLE_VALUE)
        drvlink::disconnect(o, &driver_handle, true);
    process_id = 0;
    base_address = 0;
}

bool mrv::comm::target_alive() {
    if (!process_id) return false;
    PROCESSENTRY32 pt{}; pt.dwSize = sizeof(pt);
    HANDLE hsnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hsnap == INVALID_HANDLE_VALUE) return true; // snapshot falhou != evidencia de morte
    bool found = false;
    if (Process32First(hsnap, &pt)) {
        do {
            if (pt.th32ProcessID == (DWORD)process_id &&
                !lstrcmpi(pt.szExeFile, target_process_name)) { found = true; break; }
        } while (Process32Next(hsnap, &pt));
    }
    CloseHandle(hsnap);
    return found;
}

INT32 mrv::comm::get_process_id(LPCTSTR process_name) {
    process_id = 0;
    PROCESSENTRY32 pt{}; pt.dwSize = sizeof(pt);
    HANDLE hsnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (hsnap == INVALID_HANDLE_VALUE) return 0;
    if (Process32First(hsnap, &pt)) {
        do {
            if (!lstrcmpi(pt.szExeFile, process_name)) {
                CloseHandle(hsnap);
                process_id = pt.th32ProcessID;
                mrv::logf("DRIVER", "alvo pid=%d", process_id);
                return process_id;
            }
        } while (Process32Next(hsnap, &pt));
    }
    CloseHandle(hsnap);
    mrv::logf("DRIVER", "Marvel-Win64-Shipping.exe NAO esta rodando");
    return 0;
}

uintptr_t mrv::comm::get_base() {
    MEMORY_COMMAND cmd = {};
    cmd.magic = MAGIC_CODE; cmd.code = CMD_GET_BASE; cmd.process_id = process_id;
    base_address = 0;
    if (send_command(cmd) && cmd.result != 0xDEAD0001)
        base_address = (uintptr_t)cmd.result;
    if (base_address)
        mrv::logf("DRIVER", "base Marvel = %s", mrv::hex64(base_address).c_str());
    else
        mrv::logf("DRIVER", "GET_BASE falhou result=%s", mrv::hex64(cmd.result).c_str());
    return base_address;
}

static bool io_request(COMMAND_CODE code, PVOID address, PVOID buffer, DWORD size) {
    if (!address || !buffer || !size || size > 0x1000000) return false;
    MEMORY_COMMAND cmd = {};
    cmd.magic = MAGIC_CODE; cmd.code = code; cmd.process_id = mrv::comm::process_id;
    cmd.address = (ULONGLONG)address; cmd.buffer = (ULONGLONG)buffer; cmd.size = size;
    if (!send_command(cmd)) return false;
    return nt_success(cmd.result);
}

// MEDIDO: leituras de 0x10..0x60 dentro do heap do jogo as vezes voltam com
// STATUS_ACCESS_VIOLATION por um instante (pagina recem-tocada pelo GC do
// UE5 / working set sendo re-mapeado) e na chamada seguinte dao sucesso. Sem
// re-tentativa, o ESP perde o osso/vida/nome DO JOGADOR naquela frame e o
// auditorio de offsets conclude que o campo nao existe. Re-tenta 1x so, com
// 1 ms de espera — pagina de verdade-invalida continua falhando rapido.
// auditorio de offsets conclui que o campo nao existe (uma corrente de
// ChildProperties com 200 nos morre no primeiro nos ilegivel). Tres tentativas
// com 1+2 ms de espera: pagina invalida de verdade continua falhando rapido.
bool mrv::comm::read_memory(PVOID address, PVOID buffer, DWORD size) {
    if (io_request(CMD_READ_MEM, address, buffer, size)) return true;
    Sleep(1);
    if (io_request(CMD_READ_MEM, address, buffer, size)) return true;
    Sleep(2);
    return io_request(CMD_READ_MEM, address, buffer, size);
}

bool mrv::comm::write_memory(PVOID address, PVOID buffer, DWORD size) {
    if (io_request(CMD_WRITE_MEM, address, buffer, size)) return true;
    Sleep(1);
    return io_request(CMD_WRITE_MEM, address, buffer, size);
}

bool mrv::comm::mouse_move(int dx, int dy) {
    MEMORY_COMMAND cmd = {};
    cmd.magic = MAGIC_CODE; cmd.code = CMD_MOUSE_MOVE; cmd.process_id = process_id;
    // empacota dx/dy em address/buffer (protocolo do driver)
    cmd.address = (ULONGLONG)(LONG)dx;
    cmd.buffer = (ULONGLONG)(LONG)dy;
    cmd.size = 0;
    if (send_command(cmd) && nt_success(cmd.result)) return true;
    // Fallback usermode se MouseClassServiceCallback falhar no stack HID
    INPUT inp{};
    inp.type = INPUT_MOUSE;
    inp.mi.dx = dx;
    inp.mi.dy = dy;
    inp.mi.dwFlags = MOUSEEVENTF_MOVE;
    return SendInput(1, &inp, sizeof(inp)) == 1;
}

bool mrv::comm::mouse_click(unsigned short buttonFlags) {
    MEMORY_COMMAND cmd = {};
    cmd.magic = MAGIC_CODE; cmd.code = CMD_MOUSE_CLICK; cmd.process_id = process_id;
    // driver: InjectMouseClick((USHORT)cmd.address)
    cmd.address = buttonFlags;
    if (!send_command(cmd)) return false;
    return nt_success(cmd.result);
}
