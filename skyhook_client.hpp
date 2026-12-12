#pragma once
// Cliente interno universal do DragonBurn-skyhook para marvel-esp (UE5).
// Usa SHM isolado por PID (DragonBurnSkyV3_<pid>) com SDDL restrito (Admin/SYSTEM).
#include <windows.h>
#include <sddl.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "comm.hpp"
#include "../DragonBurn-stable/DragonBurn-skyhook/ipc/skyhook_ipc.h"

#pragma comment(lib, "Advapi32.lib")

namespace mrv {
namespace skyhook {

struct SkyTarget {
    uintptr_t comp = 0;
    uint32_t  type = SKYHOOK_UE_SKY_ATMOSPHERE;
};

class Client {
public:
    void Service(int pid, bool enabled, const float rgb[3], float intensity, const std::vector<SkyTarget>& targets) {
        if (pid <= 0) {
            Shutdown();
            return;
        }
        if (pid_ != (uint32_t)pid) {
            Shutdown();
            pid_ = (uint32_t)pid;
        }

        if (!enabled) {
            if (shm_) {
                BeginSeq();
                shm_->skyEnabled = 0;
                shm_->wantUnload = 1;
                ++shm_->changeCounter;
                EndSeq();
                if (evt_) SetEvent(evt_);
            }
            return;
        }

        if (!EnsureShm(pid_)) return;

        const ULONGLONG now = GetTickCount64();
        if (now - lastHb_ >= 500) {
            lastHb_ = now;
            ++shm_->hostHeartbeat;
        }

        BeginSeq();
        shm_->targetEngine = SKYHOOK_ENGINE_UE5;
        shm_->targetPid = pid_;
        shm_->ueSkyRayleighOff = 0x048Cu;
        shm_->ueSkyLuminanceOff = 0x04F0u;
        shm_->ueSkyScaleOff = 0x0488u;
        shm_->ueSkyLightLowerOff = 0x04C8u;
        shm_->skyEnabled = 1;
        shm_->wantUnload = 0;
        shm_->r = rgb[0];
        shm_->g = rgb[1];
        shm_->b = rgb[2];
        shm_->ueSkyIntensity = intensity;
        int cnt = (int)targets.size();
        if (cnt > SKYHOOK_MAX_SKY) cnt = SKYHOOK_MAX_SKY;
        shm_->skyCount = cnt;
        for (int i = 0; i < cnt; ++i) {
            shm_->skyEntities[i] = (uint64_t)targets[i].comp;
            shm_->ueSkyTypes[i] = targets[i].type;
        }
        ++shm_->changeCounter;
        EndSeq();
        if (evt_) SetEvent(evt_);

        // Injeta a DLL se ainda nao houver heartbeat da DLL
        if (shm_->heartbeat == lastDllHb_) {
            if (now - lastInjectTry_ >= 4000) {
                lastInjectTry_ = now;
                InjectDll(pid_);
            }
        } else {
            lastDllHb_ = shm_->heartbeat;
            injected_ = true;
        }
    }

    void Shutdown() {
        if (shm_) {
            shm_->skyEnabled = 0;
            shm_->wantUnload = 1;
            if (evt_) SetEvent(evt_);
            UnmapViewOfFile(shm_);
            shm_ = nullptr;
        }
        if (map_) { CloseHandle(map_); map_ = nullptr; }
        if (evt_) { CloseHandle(evt_); evt_ = nullptr; }
        pid_ = 0;
        injected_ = false;
        lastDllHb_ = 0;
    }

    bool IsReady() const { return shm_ && shm_->state == SKYHOOK_STATE_READY; }
    int  State() const { return shm_ ? shm_->state : -1; }

private:
    HANDLE map_ = nullptr;
    HANDLE evt_ = nullptr;
    SkyHookShm* shm_ = nullptr;
    uint32_t pid_ = 0;
    bool injected_ = false;
    uint32_t lastDllHb_ = 0;
    ULONGLONG lastHb_ = 0;
    ULONGLONG lastInjectTry_ = 0;

    void BeginSeq() {
        if (!shm_) return;
        ++shm_->writeSeq;
        MemoryBarrier();
    }
    void EndSeq() {
        if (!shm_) return;
        MemoryBarrier();
        ++shm_->writeSeq;
    }

    bool EnsureShm(uint32_t pid) {
        if (shm_) return true;
        char mapName[64]{}, evtName[64]{};
        snprintf(mapName, sizeof(mapName), "%s_%lu", SKYHOOK_MAP_NAME, (unsigned long)pid);
        snprintf(evtName, sizeof(evtName), "%s_%lu", SKYHOOK_EVENT_NAME, (unsigned long)pid);

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        PSECURITY_DESCRIPTOR sd = nullptr;
        // Restrito a SYSTEM e Administradores (sem acesso a Everyone)
        if (ConvertStringSecurityDescriptorToSecurityDescriptorA(
                "D:(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
            sa.lpSecurityDescriptor = sd;
        }

        map_ = CreateFileMappingA(INVALID_HANDLE_VALUE, sd ? &sa : nullptr, PAGE_READWRITE, 0, sizeof(SkyHookShm), mapName);
        if (map_) {
            shm_ = reinterpret_cast<SkyHookShm*>(MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SkyHookShm)));
            if (shm_) {
                if (shm_->magic != SKYHOOK_MAGIC || shm_->version != SKYHOOK_VERSION) {
                    std::memset(shm_, 0, sizeof(SkyHookShm));
                    shm_->magic = SKYHOOK_MAGIC;
                    shm_->version = SKYHOOK_VERSION;
                }
                shm_->targetEngine = SKYHOOK_ENGINE_UE5;
                shm_->targetPid = pid;
            }
        }
        evt_ = CreateEventA(sd ? &sa : nullptr, FALSE, FALSE, evtName);
        if (sd) LocalFree(sd);
        return shm_ != nullptr;
    }

    static std::string ResolveDllPath() {
        char exePath[MAX_PATH]{};
        GetModuleFileNameA(nullptr, exePath, MAX_PATH);
        std::string dir(exePath);
        size_t pos = dir.find_last_of("\\/");
        if (pos != std::string::npos) dir.resize(pos + 1);

        const std::string cands[] = {
            dir + "DragonBurn-skyhook.dll",
            dir + "..\\DragonBurn-stable\\DragonBurn-skyhook\\built\\DragonBurn-skyhook.dll",
            "C:\\Users\\pc\\Documents\\mygame\\DragonBurn-stable\\DragonBurn-skyhook\\built\\DragonBurn-skyhook.dll",
        };
        for (const auto& p : cands) {
            if (GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES) return p;
        }
        return {};
    }

    bool InjectDll(uint32_t pid) {
        std::string dll = ResolveDllPath();
        if (dll.empty()) return false;

        HANDLE h = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE |
                               PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!h) return false;

        void* remote = VirtualAllocEx(h, nullptr, dll.size() + 1, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remote) {
            CloseHandle(h);
            return false;
        }
        SIZE_T written = 0;
        bool ok = WriteProcessMemory(h, remote, dll.c_str(), dll.size() + 1, &written) != FALSE;
        if (!ok) {
            ok = mrv::comm::write_memory(remote, (PVOID)dll.c_str(), (DWORD)(dll.size() + 1));
        }
        if (ok) {
            HMODULE k32 = GetModuleHandleA("kernel32.dll");
            auto loadLib = k32 ? reinterpret_cast<LPTHREAD_START_ROUTINE>(GetProcAddress(k32, "LoadLibraryA")) : nullptr;
            if (loadLib) {
                HANDLE th = CreateRemoteThread(h, nullptr, 0, loadLib, remote, 0, nullptr);
                if (th) {
                    WaitForSingleObject(th, 5000);
                    CloseHandle(th);
                }
            }
        }
        VirtualFreeEx(h, remote, 0, MEM_RELEASE);
        CloseHandle(h);
        return ok;
    }
};

inline Client g_skyClient;

} // namespace skyhook
} // namespace mrv
