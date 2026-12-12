#pragma once
// Aimbot separado — le a camera, calcula angulo, escreve ControlRotation via kernel
#include <cstdint>

struct Vec3A { double x, y, z; };

struct AimPlayer
{
    uintptr_t ps;             // PlayerState = identidade estavel do alvo
    float wx, wy, wz;          // raiz (pes)
    bool  posOk, self, enemy, alive;
    float dist;
    bool  hasBones;
    float headX, headY, headZ;
    float chestX, chestY, chestZ;
    float hipX, hipY, hipZ;
    // visibilidade aproximada (head projetado com depth valido)
    bool  vis;
    // velocidade linear (uu/s) — para lead/predicao
    float vx, vy, vz;
    bool  hasVel;
};

namespace aimbot {
    // A porta do aimbot (tecla + modificadores + modo) e decidida pela UI.
    // O aimbot pergunta a ela no proprio tick, para continuar soltando a mira no
    // instante da borda mesmo quando o render esta lento.
    typedef bool (*GateFn)();
    void set_gate(GateFn fn);
    void set_config(bool enabled, int bone, float smooth, float fovPx,
                    float maxDist, float height, bool onlyEnemy, bool visCheck,
                    bool predict, float predMul);
    void set_input(double camX, double camY, double camZ,
                   double pitch, double yaw, float fov,
                   uintptr_t pc, int ctrlRotOff,
                   uintptr_t pcm, int w, int h,
                   const AimPlayer* players, int count);
    void tick();
    bool isActive();
    bool getTargetScreen(float& sx, float& sy);
    void reset();
    // Variavel para leitura de nome do alvo travado (definida em aimbot.cpp)
    extern uintptr_t s_lockPs;
}
