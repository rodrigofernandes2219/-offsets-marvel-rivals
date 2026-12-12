// marvel-esp — ESP premium para Marvel Rivals
// Arquitetura: a fonte autoritativa de jogadores e o PlayerArray do GameState
// (varrer os 22000 atores dos niveis e o que fazia o ESP antigo desenhar lixo e
// travar). Cada jogador custa UMA leitura de bloco por ciclo.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <cmath>
#include <cstring>
#include <vector>
#include <string>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <memory>
#include <cstdio>
#include <cstdarg>
#include <unordered_map>
#include <shellapi.h>

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include "comm.hpp"
#include "offsets.hpp"
#include "aimbot.hpp"
#include "auto_update.hpp"
#include "skyhook_client.hpp"

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dcomp.lib")
#pragma comment(lib, "shell32.lib")

// o backend win32 nao declara isso (deixa em '#if 0' para nao puxar windows.h)
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// ---------------------------------------------------------------------------
// log
// ---------------------------------------------------------------------------
static FILE* g_log = nullptr;
static void L(const char* fmt, ...)
{
    if (!g_log) return;
    char msg[1024];
    va_list ap; va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    // Log repetido custa caro no leitor: cada linha e um fprintf + um fflush, e
    // o fflush espera o disco. Medido: 684 linhas identicas por minuto (o mesmo
    // aviso a cada ciclo, 30 Hz) — o conteudo nao muda, so o relogio. Uma linha
    // so volta a ser escrita se repetir depois de 2 s; no resto ela e contada,
    // e o contador sai quando ela muda. Nada some do log, so para de se duplicar.
    static char last[sizeof msg] = {};
    static unsigned reps = 0;
    static char seen[8][sizeof msg] = {};
    static ULONGLONG seenAt[8] = {};
    static int seenNext = 0;
    const ULONGLONG nowMs = GetTickCount64();
    for (int i = 0; i < 8; ++i)
        if (seenAt[i] && !strcmp(seen[i], msg) && nowMs - seenAt[i] < 2000) { ++reps; return; }
    if (!strcmp(msg, last)) { ++reps; return; }
    if (reps)
    {
        SYSTEMTIME sp; GetLocalTime(&sp);
        fprintf(g_log, "[%02u:%02u:%02u.%03u] (ultima linha repetiu %u x)\n",
                sp.wHour, sp.wMinute, sp.wSecond, sp.wMilliseconds, reps + 1);
        reps = 0;
    }
    SYSTEMTIME st; GetLocalTime(&st);
    fprintf(g_log, "[%02u:%02u:%02u.%03u] %s", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    {
        // janela de supressao: um slot por mensagem distinta, nao um so 'last'.
        // O leitor intercala 'ciclo:' com os avisos, entao a mesma avisacao voltava
        // a ser escrita a cada 2 linhas — 8 slots cobrem o giro real do ciclo.
        int slot = -1;
        for (int i = 0; i < 8; ++i) if (!strcmp(seen[i], msg)) { slot = i; break; }
        if (slot < 0) { slot = seenNext; seenNext = (seenNext + 1) & 7; }
        memcpy(seen[slot], msg, sizeof msg);
        seenAt[slot] = nowMs;
    }
    memcpy(last, msg, sizeof last);
    fflush(g_log);
}

struct Vec3 { double x, y, z; };
struct Vec2 { float x, y; };
struct FQuat { double x, y, z, w; };
static inline float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static bool PtrOk(uintptr_t v) { return mrv::comm::is_valid(v) && (v >> 40) != 0x7FF6; }

// ---------------------------------------------------------------------------
// paleta do ESP/menu — declarada antes de LoadCfg porque o ini escreve aqui
// ---------------------------------------------------------------------------
static ImVec4 g_colEnemy{ 1.00f, 0.22f, 0.28f, 1.f };
static ImVec4 g_colMate{ 0.20f, 0.85f, 0.55f, 1.f };
static ImVec4 g_colSelf{ 1.00f, 0.78f, 0.20f, 1.f };
static ImVec4 g_colDead{ 0.42f, 0.42f, 0.48f, 0.75f };
static ImVec4 g_colSky{ 0.35f, 0.25f, 0.95f, 1.f };
static const ImVec4 g_colAccent{ 0.55f, 0.36f, 0.96f, 1.f };
static const ImVec4 g_colGold{ 0.92f, 0.70f, 0.28f, 1.f };

// ---------------------------------------------------------------------------
// ajuste do usuario — salvo em marvel-esp.ini
// ---------------------------------------------------------------------------
struct Cfg
{
    bool boxCorner = true;
    bool boxFull = false;
    bool skeleton = true;
    bool headDot = true;
    bool name = true;
    bool dist = true;
    bool snap = false;
    bool glow = true;
    bool offscreen = true;
    bool fovCircle = false;
    bool showTeammate = false;
    bool showSelf = true;
    bool hideDead = false;
    bool heroTag = false;
    bool onlyVisible = false;
    bool healthBar = true;
    bool espEnabled = true;
    // aim
    bool aimEnabled = false;
    bool aimEnemiesOnly = true;  // mira so em inimigos (nunca em aliado)
    int  aimKey = 0x05;       // VK_XBUTTON2 (botao do mouse)
    int  aimBone = 0;         // 0=cabeca 1=peito 2=quadril
    float aimSmooth = 4.f;    // 1=instante 20=muito lento
    float aimFov = 200.f;
    float aimDist = 80000.f;
    bool  aimVisCheck = false; // so mira em quem esta visivel (geometria)
    bool  aimPredict = false;  // lead por velocidade
    float aimPredMul = 1.f;
    bool  noRecoil = false;    // cancela o kick de pitch enquanto atira
    float noRecoilStr = 1.f;   // 0=off 1=full 2=agressivo
    // trigger
    bool  trigEnabled = false;
    int   trigKey = 0;         // 0 = segue aimKey; >0 = tecla propria
    float trigDelay = 120.f;   // ms entre tiros
    float trigFov = 60.f;      // raio px sob a mira
    bool  rapidFire = false;   // cadencia minima (45ms) ignorando trigDelay
    // esp extras
    bool  healthText = false;  // numero de vida ao lado da barra
    bool  onlyEnemiesEsp = false; // ESP mostra so inimigos (ignora aliado/morto/self)
    bool  chams = false;       // preenche o boneco (silhueta fullbright)
    float chamsAlpha = 110.f;
    float brightness = 1.f;    // multiplicador de cor do ESP
    bool  playerScale = false; // escreve RelativeScale3D nos inimigos
    float playerScaleVal = 1.f;
    // keybinds
    int menuKey = VK_INSERT;
    int espKey = VK_F1;
    int hudKey = VK_F2;
    int exitKey = VK_END;
    float thickness = 1.6f;
    float height = 175.f;
    float maxDist = 120000.f;
    int boneMax = 32;         // ossos lidos por ciclo (custo de leitura)
    float fovPx = 140.f;
    int snapFrom = 0;
    int snapTo = 0;
    float hudScale = 1.f;
    bool showHud = true;
    bool radarEnabled = false;
    // ---- stats do alvo (AMarvelPlayerState) — so exibicao, nenhum calculo depende ----
    bool statsKD = false;          // KillScore + DeathScore
    bool statsAssist = false;      // AssistScore
    bool statsStreak = false;      // KillStreak
    bool statsScore = false;       // GameplayScore
    bool statsRank = false;        // GameplayRank
    bool statsDamage = false;      // TotalDamage
    bool statsHeal = false;        // TotalHeal
    bool statsHeroDamage = false;  // TotalHeroDamage
    bool statsHitRate = false;     // MainHitRate
    bool statsLastBlow = false;    // LastBlowHero
    bool statsSkin = false;        // SculptID
    bool statsShowHero = false;    // ShowHeroID
    bool statsHeroUid = false;     // SelectedHeroUID
    bool statsLiving = false;      // LivingState
    bool statsOnline = false;      // OnlineStatus
    bool statsPick = false;        // bCanChooseHero
    bool statsRespawn = false;     // CharacterReSpawnTime
    bool statsBot = false;         // AIDifficulty
    bool statsTrain = false;       // IsTrainAI
    bool statsBattle = false;      // BattleUID
    bool statsSpectated = false;   // bAllowBeSpectated (exige leitura extra)
    bool statsPtrs = false;        // MarvelGameState/MarvelGameMode (leitura extra)
    bool skyMod = false;           // cor do ceu via DragonBurn-skyhook (interno)
    float skyIntensity = 1.0f;     // intensidade do ceu UE5
} g_cfg;

static const char* kIniPath = "marvel-esp.ini";

static void LoadCfg()
{
    FILE* f = nullptr;
    fopen_s(&f, kIniPath, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f))
    {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        const char* k = line;
        const char* v = eq + 1;
        const int b = atoi(v);
        const float fl = (float)atof(v);
        if (!strcmp(k, "boxCorner")) g_cfg.boxCorner = b != 0;
        else if (!strcmp(k, "boxFull")) g_cfg.boxFull = b != 0;
        else if (!strcmp(k, "skeleton")) g_cfg.skeleton = b != 0;
        else if (!strcmp(k, "headDot")) g_cfg.headDot = b != 0;
        else if (!strcmp(k, "name")) g_cfg.name = b != 0;
        else if (!strcmp(k, "dist")) g_cfg.dist = b != 0;
        else if (!strcmp(k, "snap")) g_cfg.snap = b != 0;
        else if (!strcmp(k, "glow")) g_cfg.glow = b != 0;
        else if (!strcmp(k, "offscreen")) g_cfg.offscreen = b != 0;
        else if (!strcmp(k, "fovCircle")) g_cfg.fovCircle = b != 0;
        else if (!strcmp(k, "showTeammate")) g_cfg.showTeammate = b != 0;
        else if (!strcmp(k, "showSelf")) g_cfg.showSelf = b != 0;
        else if (!strcmp(k, "hideDead")) g_cfg.hideDead = b != 0;
        else if (!strcmp(k, "heroTag")) g_cfg.heroTag = b != 0;
        else if (!strcmp(k, "showHud")) g_cfg.showHud = b != 0;
        else if (!strcmp(k, "radarEnabled")) g_cfg.radarEnabled = b != 0;
        else if (!strcmp(k, "healthBar")) g_cfg.healthBar = b != 0;
        else if (!strcmp(k, "espEnabled")) g_cfg.espEnabled = b != 0;
        else if (!strcmp(k, "aimEnabled")) g_cfg.aimEnabled = b != 0;
        else if (!strcmp(k, "aimEnemiesOnly")) g_cfg.aimEnemiesOnly = b != 0;
        else if (!strcmp(k, "aimKey")) g_cfg.aimKey = b;
        else if (!strcmp(k, "aimBone")) g_cfg.aimBone = b;
        else if (!strcmp(k, "menuKey")) g_cfg.menuKey = b;
        else if (!strcmp(k, "espKey")) g_cfg.espKey = b;
        else if (!strcmp(k, "hudKey")) g_cfg.hudKey = b;
        else if (!strcmp(k, "exitKey")) g_cfg.exitKey = b;
        else if (!strcmp(k, "colEnemy")) sscanf_s(v, "%f:%f:%f:%f", &g_colEnemy.x, &g_colEnemy.y, &g_colEnemy.z, &g_colEnemy.w);
        else if (!strcmp(k, "colMate")) sscanf_s(v, "%f:%f:%f:%f", &g_colMate.x, &g_colMate.y, &g_colMate.z, &g_colMate.w);
        else if (!strcmp(k, "colSelf")) sscanf_s(v, "%f:%f:%f:%f", &g_colSelf.x, &g_colSelf.y, &g_colSelf.z, &g_colSelf.w);
        else if (!strcmp(k, "colDead")) sscanf_s(v, "%f:%f:%f:%f", &g_colDead.x, &g_colDead.y, &g_colDead.z, &g_colDead.w);
        else if (!strcmp(k, "thickness")) g_cfg.thickness = Clampf(fl, 1.f, 4.f);
        else if (!strcmp(k, "height")) g_cfg.height = Clampf(fl, 120.f, 240.f);
        else if (!strcmp(k, "maxDist")) g_cfg.maxDist = fl;
        else if (!strcmp(k, "fovPx")) g_cfg.fovPx = fl;
        else if (!strcmp(k, "aimFov")) g_cfg.aimFov = fl;
        else if (!strcmp(k, "aimSmooth")) g_cfg.aimSmooth = Clampf(fl, 1.f, 20.f);
        else if (!strcmp(k, "aimDist")) g_cfg.aimDist = fl;
        else if (!strcmp(k, "aimVisCheck")) g_cfg.aimVisCheck = b != 0;
        else if (!strcmp(k, "aimPredict")) g_cfg.aimPredict = b != 0;
        else if (!strcmp(k, "aimPredMul")) g_cfg.aimPredMul = Clampf(fl, 0.f, 2.f);
        else if (!strcmp(k, "trigEnabled")) g_cfg.trigEnabled = b != 0;
        else if (!strcmp(k, "trigKey")) g_cfg.trigKey = b;
        else if (!strcmp(k, "trigDelay")) g_cfg.trigDelay = Clampf(fl, 30.f, 500.f);
        else if (!strcmp(k, "rapidFire")) g_cfg.rapidFire = b != 0;
        else if (!strcmp(k, "trigFov")) g_cfg.trigFov = Clampf(fl, 10.f, 200.f);
        else if (!strcmp(k, "healthText")) g_cfg.healthText = b != 0;
        else if (!strcmp(k, "onlyEnemiesEsp")) g_cfg.onlyEnemiesEsp = b != 0;
        else if (!strcmp(k, "onlyVisible")) g_cfg.onlyVisible = b != 0;
        else if (!strcmp(k, "chams")) g_cfg.chams = b != 0;
        else if (!strcmp(k, "chamsAlpha")) g_cfg.chamsAlpha = Clampf(fl, 20.f, 255.f);
        else if (!strcmp(k, "brightness")) g_cfg.brightness = Clampf(fl, 0.3f, 2.f);
        else if (!strcmp(k, "playerScale")) g_cfg.playerScale = b != 0;
        else if (!strcmp(k, "playerScaleVal")) g_cfg.playerScaleVal = Clampf(fl, 0.25f, 4.f);
        else if (!strcmp(k, "hudScale")) g_cfg.hudScale = Clampf(fl, 0.8f, 2.f);
        else if (!strcmp(k, "snapFrom")) g_cfg.snapFrom = b;
        else if (!strcmp(k, "snapTo")) g_cfg.snapTo = b;
        else if (!strcmp(k, "boneMax")) g_cfg.boneMax = b < 1 ? 1 : (b > 64 ? 64 : b);
        else if (!strcmp(k, "statsKD")) g_cfg.statsKD = b != 0;
        else if (!strcmp(k, "statsAssist")) g_cfg.statsAssist = b != 0;
        else if (!strcmp(k, "statsStreak")) g_cfg.statsStreak = b != 0;
        else if (!strcmp(k, "statsScore")) g_cfg.statsScore = b != 0;
        else if (!strcmp(k, "statsRank")) g_cfg.statsRank = b != 0;
        else if (!strcmp(k, "statsDamage")) g_cfg.statsDamage = b != 0;
        else if (!strcmp(k, "statsHeal")) g_cfg.statsHeal = b != 0;
        else if (!strcmp(k, "statsHeroDamage")) g_cfg.statsHeroDamage = b != 0;
        else if (!strcmp(k, "statsHitRate")) g_cfg.statsHitRate = b != 0;
        else if (!strcmp(k, "statsLastBlow")) g_cfg.statsLastBlow = b != 0;
        else if (!strcmp(k, "statsSkin")) g_cfg.statsSkin = b != 0;
        else if (!strcmp(k, "statsShowHero")) g_cfg.statsShowHero = b != 0;
        else if (!strcmp(k, "statsHeroUid")) g_cfg.statsHeroUid = b != 0;
        else if (!strcmp(k, "statsLiving")) g_cfg.statsLiving = b != 0;
        else if (!strcmp(k, "statsOnline")) g_cfg.statsOnline = b != 0;
        else if (!strcmp(k, "statsPick")) g_cfg.statsPick = b != 0;
        else if (!strcmp(k, "statsRespawn")) g_cfg.statsRespawn = b != 0;
        else if (!strcmp(k, "statsBot")) g_cfg.statsBot = b != 0;
        else if (!strcmp(k, "statsTrain")) g_cfg.statsTrain = b != 0;
        else if (!strcmp(k, "statsBattle")) g_cfg.statsBattle = b != 0;
        else if (!strcmp(k, "statsSpectated")) g_cfg.statsSpectated = b != 0;
        else if (!strcmp(k, "statsPtrs")) g_cfg.statsPtrs = b != 0;
        else if (!strcmp(k, "skyMod")) g_cfg.skyMod = b != 0;
        else if (!strcmp(k, "skyIntensity")) g_cfg.skyIntensity = Clampf(fl, 0.1f, 4.0f);
        else if (!strcmp(k, "colSky")) sscanf_s(v, "%f:%f:%f:%f", &g_colSky.x, &g_colSky.y, &g_colSky.z, &g_colSky.w);
    }
    fclose(f);
    L("cfg: box corner=%d full=%d esp=%d soVisivel=%d soInimigos=%d escondeMorto=%d gl=%d\n",
      (int)g_cfg.boxCorner, (int)g_cfg.boxFull, (int)g_cfg.espEnabled, (int)g_cfg.onlyVisible,
      (int)g_cfg.onlyEnemiesEsp, (int)g_cfg.hideDead, (int)g_cfg.glow);
}

static void SaveCfg()
{
    FILE* f = nullptr;
    fopen_s(&f, kIniPath, "w");
    if (!f) return;
    fprintf(f, "boxCorner=%d\nboxFull=%d\nskeleton=%d\nheadDot=%d\nname=%d\ndist=%d\nsnap=%d\nglow=%d\noffscreen=%d\n",
            (int)g_cfg.boxCorner, (int)g_cfg.boxFull, (int)g_cfg.skeleton, (int)g_cfg.headDot, (int)g_cfg.name,
            (int)g_cfg.dist, (int)g_cfg.snap, (int)g_cfg.glow, (int)g_cfg.offscreen);
    fprintf(f, "fovCircle=%d\nshowTeammate=%d\nshowSelf=%d\nshowHud=%d\nhideDead=%d\nheroTag=%d\n", (int)g_cfg.fovCircle,
            (int)g_cfg.showTeammate, (int)g_cfg.showSelf, (int)g_cfg.showHud, (int)g_cfg.hideDead, (int)g_cfg.heroTag);
    fprintf(f, "healthBar=%d\nespEnabled=%d\naimEnabled=%d\naimEnemiesOnly=%d\n", (int)g_cfg.healthBar, (int)g_cfg.espEnabled,
            (int)g_cfg.aimEnabled, (int)g_cfg.aimEnemiesOnly);
    fprintf(f, "aimKey=%d\naimBone=%d\nmenuKey=%d\nespKey=%d\nhudKey=%d\nexitKey=%d\n", g_cfg.aimKey, g_cfg.aimBone,
            g_cfg.menuKey, g_cfg.espKey, g_cfg.hudKey, g_cfg.exitKey);
    fprintf(f, "skyMod=%d\nskyIntensity=%.3f\ncolSky=%.3f:%.3f:%.3f:%.3f\n",
            (int)g_cfg.skyMod, g_cfg.skyIntensity, g_colSky.x, g_colSky.y, g_colSky.z, g_colSky.w);
    fprintf(f, "aimVisCheck=%d\naimPredict=%d\naimPredMul=%.2f\n", (int)g_cfg.aimVisCheck, (int)g_cfg.aimPredict, g_cfg.aimPredMul);
    fprintf(f, "trigEnabled=%d\ntrigKey=%d\ntrigDelay=%.0f\ntrigFov=%.0f\nrapidFire=%d\n",
            (int)g_cfg.trigEnabled, g_cfg.trigKey, g_cfg.trigDelay, g_cfg.trigFov, (int)g_cfg.rapidFire);
    fprintf(f, "healthText=%d\nonlyEnemiesEsp=%d\nonlyVisible=%d\nchams=%d\nchamsAlpha=%.0f\nbrightness=%.2f\nplayerScale=%d\nplayerScaleVal=%.2f\nradarEnabled=%d\n",
            (int)g_cfg.healthText, (int)g_cfg.onlyEnemiesEsp, (int)g_cfg.onlyVisible, (int)g_cfg.chams, g_cfg.chamsAlpha, g_cfg.brightness,
            (int)g_cfg.playerScale, g_cfg.playerScaleVal, (int)g_cfg.radarEnabled);
    fprintf(f, "colEnemy=%.3f:%.3f:%.3f:%.3f\ncolMate=%.3f:%.3f:%.3f:%.3f\n",
            g_colEnemy.x, g_colEnemy.y, g_colEnemy.z, g_colEnemy.w,
            g_colMate.x, g_colMate.y, g_colMate.z, g_colMate.w);
    fprintf(f, "colSelf=%.3f:%.3f:%.3f:%.3f\ncolDead=%.3f:%.3f:%.3f:%.3f\n",
            g_colSelf.x, g_colSelf.y, g_colSelf.z, g_colSelf.w,
            g_colDead.x, g_colDead.y, g_colDead.z, g_colDead.w);
    fprintf(f, "thickness=%.3f\nheight=%.3f\nmaxDist=%.1f\nfovPx=%.1f\naimFov=%.1f\naimSmooth=%.1f\naimDist=%.1f\nhudScale=%.3f\n",
            g_cfg.thickness, g_cfg.height, g_cfg.maxDist, g_cfg.fovPx, g_cfg.aimFov, g_cfg.aimSmooth, g_cfg.aimDist, g_cfg.hudScale);
    fprintf(f, "snapFrom=%d\nsnapTo=%d\nboneMax=%d\n", g_cfg.snapFrom, g_cfg.snapTo, g_cfg.boneMax);
    fprintf(f, "statsKD=%d\nstatsAssist=%d\nstatsStreak=%d\nstatsScore=%d\nstatsRank=%d\n",
            (int)g_cfg.statsKD, (int)g_cfg.statsAssist, (int)g_cfg.statsStreak, (int)g_cfg.statsScore, (int)g_cfg.statsRank);
    fprintf(f, "statsDamage=%d\nstatsHeal=%d\nstatsHeroDamage=%d\nstatsHitRate=%d\nstatsLastBlow=%d\n",
            (int)g_cfg.statsDamage, (int)g_cfg.statsHeal, (int)g_cfg.statsHeroDamage, (int)g_cfg.statsHitRate, (int)g_cfg.statsLastBlow);
    fprintf(f, "statsSkin=%d\nstatsShowHero=%d\nstatsHeroUid=%d\nstatsLiving=%d\nstatsOnline=%d\n",
            (int)g_cfg.statsSkin, (int)g_cfg.statsShowHero, (int)g_cfg.statsHeroUid, (int)g_cfg.statsLiving, (int)g_cfg.statsOnline);
    fprintf(f, "statsPick=%d\nstatsRespawn=%d\nstatsBot=%d\nstatsTrain=%d\nstatsBattle=%d\n",
            (int)g_cfg.statsPick, (int)g_cfg.statsRespawn, (int)g_cfg.statsBot, (int)g_cfg.statsTrain, (int)g_cfg.statsBattle);
    fprintf(f, "statsSpectated=%d\nstatsPtrs=%d\n", (int)g_cfg.statsSpectated, (int)g_cfg.statsPtrs);
    fclose(f);
}

// ---------------------------------------------------------------------------
// nomes reais (FNamePool do UE5) — regra MEDIDA nesta build pelo probe_names:
//   entrada(idx) = blocos[idx >> 16] + (idx & 0xFFFF) * 4
//   [u32 = o PROPRIO indice][u16 header = (len<<1) | wide 0x8000][ANSI/wchar]
// O u32 guardar o indice de volta serve de validador: um nome so e aceito
// quando o indice gravado bater com o indice pedido. Sem isso so sairia lixo.
// ---------------------------------------------------------------------------
static bool RB(uintptr_t address, void* buf, DWORD size)
{
    return PtrOk(address) && mrv::comm::read_buf(address, buf, size);
}

// Le ate `span` bytes PARANDO no primeiro chunk que o driver nao responde. Um
// objeto UE raramente termina numa fronteira de pagina mapeada: pedir 0x6000 de
// um ASC de 0x4000 faz a leitura inteira falhar e o scan enxerga "nada". Retorna
// quantos bytes validos a mais existem em buf.
static DWORD RB_upto(uintptr_t address, unsigned char* blk, DWORD span)
{
    if (!PtrOk(address)) return 0;
    const DWORD kChunk = 0x200;   // teto do CMD_READ_MEM no driver
    DWORD got = 0;
    while (got < span)
    {
        const DWORD n = (span - got < kChunk) ? (span - got) : kChunk;
        if (!mrv::comm::read_buf(address + got, blk + got, n)) break;
        got += n;
    }
    return got;
}

static std::vector<uintptr_t> g_blocks;
static bool g_namesOk = false;

static uintptr_t EntryAddr(int32_t idx)
{
    if (!g_namesOk || idx < 0) return 0;
    const int chunk = idx >> 16;
    if (chunk >= (int)g_blocks.size()) return 0;
    const uintptr_t blk = g_blocks[chunk];
    return PtrOk(blk) ? blk + (uintptr_t)(idx & 0xFFFF) * 4 : 0;
}

static bool EntryStr(uintptr_t entry, int32_t selfExpect, std::string& out)
{
    out.clear();
    unsigned char raw[0x70] = {};
    if (!RB(entry, raw, sizeof(raw))) return false;
    int32_t self = 0; memcpy(&self, raw, 4);
    if (selfExpect >= 0 && self != selfExpect) return false;
    uint16_t hdr = 0; memcpy(&hdr, raw + 4, 2);
    const int len = hdr >> 1;
    if (len <= 0 || len > 48) return false;
    const bool wide = (hdr & 0x8000) != 0;
    if (6 + len * (wide ? 2 : 1) > (int)sizeof(raw)) return false;
    char s[64] = {};
    for (int i = 0; i < len; ++i)
    {
        const unsigned char lo = raw[6 + i * (wide ? 2 : 1)];
        const unsigned char hi = wide ? raw[6 + i * 2 + 1] : 0;
        const unsigned char c = hi ? '?' : lo;
        s[i] = (c < 32 || c > 126) ? '?' : (char)c;
    }
    s[len] = 0;
    out = s;
    return true;
}

static std::string GetName(int32_t idx)
{
    std::string s;
    return EntryStr(EntryAddr(idx), idx, s) ? s : std::string();
}

// FName em um endereco: +0 ComparisonIndex, +4 Number. O Number so vale quando e
// pequeno (nesta build o +0x1C de UObject costuma ser lixo de flags).
static std::string NameAt(uintptr_t where)
{
    uint32_t w[2] = {};
    if (!RB(where, w, sizeof(w))) return "";
    std::string s;
    if (!EntryStr(EntryAddr((int32_t)w[0]), (int32_t)w[0], s)) return "";
    if (w[1] > 0 && w[1] < 0x100000u) s += "_" + std::to_string((long long)(w[1] - 1));
    return s;
}

static std::string ObjName(uintptr_t o) { return o ? NameAt(o + 0x18) : std::string(); }

static std::string ClassName(uintptr_t o)
{
    uintptr_t cls = 0;
    if (!o || !mrv::comm::try_read<uintptr_t>(o + 0x10, cls) || !PtrOk(cls)) return "";
    return NameAt(cls + 0x18);
}

static bool InitNamePool(uintptr_t base)
{
    uintptr_t rvas[] = { Off::NamePool, Off::NamePool - 8, Off::NamePool - 0x10, Off::GNames };
    for (uintptr_t rva : rvas)
    {
        if (!rva) continue;
        unsigned char head[0x20] = {};
        if (!RB(base + rva, head, sizeof(head))) continue;
        uint32_t maxIdx = 0, cursor = 0; uintptr_t blk0 = 0;
        memcpy(&maxIdx, head + 8, 4);
        memcpy(&cursor, head + 0xC, 4);
        memcpy(&blk0, head + 0x10, 8);
        if (maxIdx < 1 || maxIdx > 0x4000 || cursor < 1 || cursor > 0x40000u || !PtrOk(blk0)) continue;
        const uintptr_t arr = base + rva + 0x10;   // o array e INLINE no .data
        const int nn = (int)maxIdx + 1;
        std::vector<uintptr_t> blocks(nn, 0);
        int valid = 0;
        for (int at = 0; at < nn; at += 64)
        {
            const int n = (nn - at < 64) ? (nn - at) : 64;
            std::vector<unsigned char> raw(n * 8, 0);
            if (!RB(arr + (uintptr_t)at * 8, raw.data(), (DWORD)raw.size())) break;
            for (int k = 0; k < n; ++k)
            {
                uintptr_t v = 0; memcpy(&v, raw.data() + k * 8, 8);
                if (PtrOk(v)) { blocks[at + k] = v; ++valid; }
            }
        }
        if (valid < 2) continue;
        g_blocks = std::move(blocks);
        g_namesOk = true;
        const std::string n0 = GetName(0), n3 = GetName(3), n8 = GetName(8);
        if (n0 == "None" && n3 == "ByteProperty" && n8 == "IntProperty")
        {
            L("nomes: pool OK em RVA 0x%llX (%d blocos)\n", (unsigned long long)rva, valid);
            return true;
        }
        L("nomes: pool em RVA 0x%llX nao bateu ('%s','%s','%s')\n",
          (unsigned long long)rva, n0.c_str(), n3.c_str(), n8.c_str());
        g_namesOk = false;
        g_blocks.clear();
    }
    L("nomes: pool NAO resolvido — re-mecca com probe_names.exe\n");
    return false;
}

// ---------------------------------------------------------------------------
// estado do mundo
// ---------------------------------------------------------------------------
struct Resolved
{
    int psArray = -1;      // GameState -> PlayerArray
    int psPawn = -1;       // PlayerState -> pawn
    int psName = -1;       // PlayerState -> nome (FName nesta build, ver BlockName)
    int psTeam = -1;       // PlayerState -> identificador de time
    int psAlive = -1;      // PlayerState -> byte de "vivo"
    int psHero = -1;       // PlayerState -> id do heroi
    bool reflName = false; // o nome ja veio da reflexao do processo vivo
    int namedOk = 0, namedTot = 0;  // nomes que decodificaram no ultimo ciclo
    bool reflTeam = false, reflAlive = false, reflHero = false;
    bool teamIsPtr = false;
    bool psPawnTried = false;  // ja tentou achar PlayerState->pawn neste mundo
    int pawnRoot = -1;     // pawn -> RootComponent (descoberto em runtime)
    int rootPos = (int)Off::ComponentToWorldTranslation;
    int pcm = (int)Off::PlayerCameraManager;
    int ackPawn = (int)Off::AcknowledgedPawn;
    int cameraCache = (int)Off::CameraCachePrivate;
    int nameCursor = 0x300;  // progresso da varredura de nome
    int teamCursor = 0x300;
    int arrayCursor = 0x400; // progresso da varredura do PlayerArray

    // ---- ossos: medidos dentro de partida, nunca chutados ----
    int meshCst = -1;       // mesh -> ComponentSpaceTransforms
    int cstStride = 0;      // 0x30 float | 0x50/0x60 double (LWC)
    int cstTrOff = 0;       // traducao dentro do FTransform
    int boneCount = 0;
    int meshSk = -1;        // mesh -> offset do objeto Skeleton
    uintptr_t skPtr = 0;    // Skeleton resolvido (cache da hierarquia)
    int skTree = -1;        // skeleton -> BoneTree
    int treeParent = -1;    // dentro do no: offset do int32 pai
    int treeName = 0;       // dentro do no: offset do FName
    int treeNode = 0x10;
    int meshC2W = (int)Off::ComponentToWorld; // mesh -> ComponentToWorld
    int c2WUnit = 8;                         // 8 = FTransform double | 4 = float
    bool bonesTried = false;
    int bonesFails = 0;     // tentativas de medir os ossos neste mundo
    // 1 = ComponentSpaceTransforms do mesh | 2 = hitboxes reais do jogo
    int bonesMode = 0;
    int compListOff = -1;          // actor+0x? -> TArray<UActorComponent*>
    std::string meshCls;           // classe decodificada do mesh achado

    // ---- aim: PlayerController -> ControlRotation ----
    uintptr_t pc = 0;              // PlayerController atual
    int ctrlRotOff = -1;           // pc -> ControlRotation (FRotator)

    // ---- cache de meshes que funcionaram por actor ----
    struct MeshEntry { uintptr_t actor; uintptr_t mesh; };
    std::vector<MeshEntry> meshCache;

    // ---- vida: par (current, max) achado por validacao estrutural ----
    std::string hpCls;            // classe do componente de atributos adotado
    int hpCur = (int)Off::AttributeSetHealthCur;   // set -> Health.CurrentValue
    int hpMax = (int)Off::AttributeSetMaxHealth;   // set -> MaxHealth.BaseValue
    bool hpDbl = false;     // atributo em double em vez de float
    bool hpTried = false;   // legacia: a resolucao agora e por hpOk + hpTries
    bool hpOk = false;      // a cadeia esta resolvida e adotada
    int  hpTries = 0;       // tentativas de resolucao neste mundo
    int  hpTier = 1;        // 1 = par com pad zerado | 2 = fallback nao-zerado
    // Offsets da cadeia de vida. Começam no valor do SDK compilado e sao
    // re-derivados estruturalmente no vivo quando o patch muda a build —
    // um patch move SpawnedAttributes (foi +0x3DC8 -> +0x3E80 no S10.5->out
    // sem mexer em Health/MaxHealth dentro do set), entao nada aqui pode
    // ser tratado como constante.
    int ascOff = (int)Off::AbilitySystemComponent;         // actor  -> ASC
    int spawnedAttrOff = (int)Off::SpawnedAttributes;      // ASC    -> TArray<UAttributeSet*>

    // classe decodificada de cada actor = heroi real (cache, 1 leitura por actor)
    struct Named { uintptr_t key = 0; std::string name; };
    std::vector<Named> heroCache;
};

struct Player
{
    uintptr_t ps = 0, pawn = 0, root = 0, actor = 0;
    Vec3 pos{};
    bool posOk = false;
    bool self = false;
    bool enemy = true;
    bool alive = true;
    int team = 0;
    float dist = 0.f;
    float hp = -1.f, hpMax = -1.f;
    char name[40] = "";
    Vec2 sHead{}, sFeet{};
    bool onScreen = false;
    int group = -1;
    std::vector<Vec3> bones;       // ossos REAIS em coordenadas de mundo
    std::vector<int32_t> bonePar;  // pai de cada osso (-1 = raiz)
    std::vector<uint8_t> boneCore; // 1 = osso anatomico principal (ignora cabelo/capa/dedos/face/arma)
    int headBone = -1;             // indice semantico da cabeca (TreeCache)
    int chestBone = -1;            // indice semantico do peito
    int hipBone = -1;              // indice semantico do quadril
    std::string hero;              // id numerico do heroi (PlayerState)
    std::string heroName;          // classe decodificada do actor (= heroi real)
    // visibilidade aproximada + velocidade (preenchidos no fim do ciclo)
    bool  vis = false;             // projetado com depth valido e sem bloqueio grosseiro
    float vx = 0, vy = 0, vz = 0;  // uu/s
    bool  hasVel = false;

    // ---- stats do PlayerState (dump + 0x280) — so exibicao, fora de qualquer calculo ----
    bool statsOk = false;
    int  kills = -1, deaths = -1, assists = -1, streak = -1;
    int  score = -1, rank = -1;
    float dmg = -1.f, heal = -1.f, hitRate = -1.f, heroDmg = -1.f;
    int  lastBlow = -1;
    int  sculptId = -1, showHeroId = -1, selHeroUid = -1;
    int  living = -1, online = -1, canPick = -1;
    int  aiDiff = -1, isTrain = -1;
    long long respawnTime = 0;
    int  battleUid = -1;
    int  beSpectated = -1;
    uintptr_t pGameState = 0, pGameMode = 0;
};

struct Snapshot
{
    std::vector<Player> players;
    Vec3 cam{};
    Vec3 camRot{};
    float fov = 90.f;
    bool camOk = false;
    bool inMatch = false;
    int psCount = 0;
    unsigned long long reads = 0, fails = 0;
    double cycleMs = 0.0;
    int actorCount = 0;
    char stage[128] = "";
    uintptr_t pcm = 0;  // PlayerCameraManager — para o aim escrever a rotacao
};
// O snapshot publicado e IMUTAVEL: o leitor monta, publica o ponteiro e ninguem
// mais copia vetor nenhum. O render so pega o shared_ptr (uma atribuicao de 8
// bytes com refcount), entao os ~10 jogadores com ossos e strings deixam de ser
// copiados 120 vezes por segundo.
static std::shared_ptr<const Snapshot> g_snap[2] = { std::make_shared<const Snapshot>(), std::make_shared<const Snapshot>() };
static std::mutex g_snapMtx;
static int g_snapIdx = 0;
static Resolved g_off;
static bool g_running = true;
static bool g_psDump = false;  // --psdump: despeja os stats lidos do PlayerState no log
static bool g_ascDiag = false; // --ascdiag: loga o ground truth do ASC/AttributeSet da build viva

// ---------------------------------------------------------------------------
// projection world->screen (base UE: Z pra cima, yaw em Z, pitch em Y)
// ---------------------------------------------------------------------------
struct Cam
{
    Vec3 loc{};
    Vec3 rot{};
    float fov = 90.f;
    double focal = 0.0;
    double fx = 0, fy = 0, fz = 0;
    double rx = 0, ry = 0, rz = 0;
    double ux = 0, uy = 0, uz = 0;
};

static void CamPrepare(Cam& c, int w, int h)
{
    const double p = c.rot.x * 3.141592653589793 / 180.0;
    const double y = c.rot.y * 3.141592653589793 / 180.0;
    const double sp = sin(p), cp = cos(p), sy = sin(y), cy = cos(y);
    c.fx = cp * cy; c.fy = cp * sy; c.fz = sp;
    c.rx = -sy; c.ry = cy; c.rz = 0.0;
    c.ux = -sp * cy; c.uy = -sp * sy; c.uz = cp;
    double fovRad = c.fov * 3.141592653589793 / 180.0;
    if (fovRad < 0.05) fovRad = 0.05;
    c.focal = (w / 2.0) / tan(fovRad / 2.0);
}

// Projeta; depth sai por referencia para o ESP saber se o alvo esta atras.
static bool W2S(const Cam& c, int w, int h, const Vec3& world, Vec2& out, double& depth)
{
    const double dx = world.x - c.loc.x, dy = world.y - c.loc.y, dz = world.z - c.loc.z;
    depth = dx * c.fx + dy * c.fy + dz * c.fz;
    const double tx = dx * c.rx + dy * c.ry + dz * c.rz;
    const double ty = dx * c.ux + dy * c.uy + dz * c.uz;
    if (depth < 10.0) return false;
    out.x = (float)(w / 2.0 + tx * c.focal / depth);
    out.y = (float)(h / 2.0 - ty * c.focal / depth);
    return out.x == out.x && out.y == out.y;
}

// ---------------------------------------------------------------------------
// parse de um bloco de PlayerState
// ---------------------------------------------------------------------------
// FString do UE5 e o TArray<TCHAR> com o allocator padrao, entao o layout MEDIDO
// (raw de --psdump em PlayerState::PlayerNamePrivate, tamanho 0x10 na reflexao) e:
//     +0x00 ponteiro dos caracteres   +0x08 ArrayNum   +0x0C ArrayMax
// O decoder antigo lia num em +0 e o ponteiro em +8 — com o ponteiro primeiro,
// os 4 bytes baixos do endereco viravam o 'Length' (sempre fora de 2..33) e NENHUM
// nome passava da validacao. Daqui tambem so sai string que existe de verdade.
static bool BlockFString(const unsigned char* buf, size_t n, int o, char* out, int cap)
{
    if (o + 0x10 > (int)n) return false;
    uintptr_t dp = 0;
    int32_t num = 0, maxL = 0;
    memcpy(&dp, buf + o, 8);
    memcpy(&num, buf + o + 8, 4);
    memcpy(&maxL, buf + o + 0xC, 4);
    // 'Max' pode vir 0 em string movida/fria: so exige consistencia minima.
    if (num < 2 || num > 34 || maxL < num - 1 || maxL > 1024) return false;
    wchar_t raw[40] = {};
    const DWORD bytes = (DWORD)(std::min<int>(num, 32) * 2);
    // ATENCAO: FString inclui o NUL em num — a validade compara so os caracteres
    // REAIS (num-1). Antes o NUL caia no teste e TODO nome era rejeitado.
    if (!PtrOk(dp) || !mrv::comm::read_buf(dp, raw, bytes)) return false;
    for (int k = 0; k < num - 1 && k < 32; ++k)
        if (raw[k] < 32 || raw[k] > 126) return false;
    for (int k = 0; k < num - 1 && k < cap - 1; ++k) out[k] = (char)raw[k];
    out[std::min(num - 1, cap - 1)] = 0;
    return out[0] != 0;
}

// Nome do jogador dentro do bloco ja lido. Duas codificacoes possiveis para
// PlayerNamePrivate e as duas sao tentadas, na ordem do que a memoria mostra:
//  1) FString (TArray<TCHAR>): ponteiro em +0, ArrayNum em +8 — e o caso desta
//     build (tamanho 0x10 na reflexao e o raw de --psdump com um heap-ponteiro
//     valido em +0 e 21 em +8).
//  2) FName (outra build da UE): indice da FNamePool em +0, Number em +4.
// Cada uma so e aceita quando valida de verdade, entao nao tem nome inventado.
static bool BlockName(const unsigned char* buf, size_t n, int o, char* out, int cap)
{
    out[0] = 0;
    if (o < 0 || o + 8 > (int)n) return false;
    if (BlockFString(buf, n, o, out, cap)) return true;
    out[0] = 0;
    int32_t idx = 0, num = 0;
    memcpy(&idx, buf + o, 4);
    memcpy(&num, buf + o + 4, 4);
    if (idx >= 0 && idx <= 0x800000)
    {
        // O nome de um jogador nao muda durante a partida e o leitor roda a 30 Hz:
        // sem cache seriam ~17 idas ao FNamePool por ciclo so por curiosidade.
        static std::unordered_map<uint64_t, std::string> cache;
        const uint64_t key = ((uint64_t)(uint32_t)idx << 32) | (uint32_t)num;
        auto it = cache.find(key);
        if (it == cache.end())
        {
            std::string s = GetName(idx);
            if (!s.empty() && s.size() < 64 && num > 0 && num < 0x100000)
                s += "_" + std::to_string((long long)(num - 1));
            if (cache.size() > 4096) cache.clear();
            it = cache.emplace(key, std::move(s)).first;
        }
        if (!it->second.empty())
        {
            snprintf(out, cap, "%s", it->second.c_str());
            return out[0] != 0;
        }
    }
    return BlockFString(buf, n, o, out, cap);
}

static bool UnitQuat(const FQuat& q)
{
    const double m = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return m > 0.95 && m < 1.05;
}

static bool SanePos(const Vec3& v)
{
    const double m = std::abs(v.x) + std::abs(v.y) + std::abs(v.z);
    return m > 50.0 && std::abs(v.x) < 4e6 && std::abs(v.y) < 4e6 && std::abs(v.z) < 2e6;
}

// localiza o RootComponent de um pawn: componente com quat unitario em +0x1B0 e
// translacao sana em +0x1D0. Retorna o offset dentro do pawn.
static int FindRootOffset(uintptr_t pawn, int hint)
{
    static unsigned char buf[0x1000];
    const int lo = 0x2B0;
    if (!mrv::comm::read_buf(pawn + lo, buf, 0x1000)) return -1;

    auto valida = [&](uintptr_t comp, Vec3& t) {
        FQuat q{};
        if (!mrv::comm::read_buf(comp + Off::ComponentToWorld, &q, sizeof(q))) return false;
        if (!UnitQuat(q)) return false;
        if (!mrv::comm::read_buf(comp + Off::ComponentToWorldTranslation, &t, sizeof(t))) return false;
        return SanePos(t);
    };

    // 1) o hint (offset conhecido do RootComponent) — 2 leituras
    {
        uintptr_t comp = 0;
        const int o = hint - lo;
        if (o >= 0 && o + 8 <= 0x1000)
        {
            memcpy(&comp, buf + o, 8);
            Vec3 t{};
            if (PtrOk(comp) && valida(comp, t)) return hint;
        }
    }
    // 2) varre candidatos, do mais baixo para o mais alto (RootComponent costuma
    //    vir antes dos componentes de mesh), com teto de verificacoes por ciclo
    int verif = 0;
    for (int o = 0; o + 8 <= 0x1000 && verif < 32; o += 8)
    {
        uintptr_t comp = 0;
        memcpy(&comp, buf + o, 8);
        if (!PtrOk(comp)) continue;
        ++verif;
        Vec3 t{};
        if (valida(comp, t)) return lo + o;
    }
    return -1;
}

static const int PS_BLOCK = 0x300 + 0x800; // le PlayerState de 0x300 ate 0x800

using Blocks = std::vector<std::vector<unsigned char>>;

// coleta o nome de cada jogador para um offset candidato; exige que sejam todos
// diferentes (2 jogadores com o mesmo apelido nao e o campo de nome)
static int GatherNames(const Blocks& blocks, int off, char names[][40], int maxNames)
{
    int ok = 0;
    for (size_t i = 0; i < blocks.size(); ++i)
    {
        char nm[40] = "";
        const int o = off - 0x300;
        if (o < 0 || o + 0x18 > PS_BLOCK) return 0;
        if (!BlockName(blocks[i].data() + o, (size_t)(PS_BLOCK - o), 0, nm, 40)) continue;
        for (int k = 0; k < ok; ++k)
            if (!strcmp(names[k], nm)) return -1;  // duplicado -> nao e nome
        if (ok < maxNames) strcpy(names[ok], nm);
        ++ok;
    }
    return ok;
}

// primeiro candidato que der nome unico pra quase todo mundo
static int ResolveNameOffset(const Blocks& blocks)
{
    const int known = (int)Off::PlayerNamePrivate; // 0x7C0 CONFIRMADO pelo probe_namex
    // offset confirmado — usa direto sem validacao estrita (o probe provou que funciona)
    if (known >= 0x300 && known < 0x300 + PS_BLOCK)
    {
        L("nome: usando offset confirmado PlayerState+0x%X\n", known);
        return known;
    }
    char names[32][40];
    int tried = 0;
    const int end = 0x300 + PS_BLOCK - 0x18;
    if (g_off.nameCursor >= end) g_off.nameCursor = 0x300;  // recomeca quando esgotar
    for (int o = g_off.nameCursor; o < end && tried < 40; o += 8, ++tried)
    {
        g_off.nameCursor = o + 8;
        const int n = GatherNames(blocks, o, names, 32);
        if (n >= 3 && n >= (int)blocks.size() - 1)
        {
            L("nome: descoberto PlayerState+0x%X (%d unicos de %d)\n", o, n, (int)blocks.size());
            return o;
        }
    }
    return -1;
}

// time: valor pequeno (0..8) que divide o grupo em 2..4 facoes
static int ResolveTeamOffset(const Blocks& blocks)
{
    const size_t n = blocks.size();
    if (n < 4) return -1;
    auto testa = [&](int off) {
        if (off < 0x300 || off + 4 > 0x300 + PS_BLOCK) return false;
        const int o = off - 0x300;
        int seen[9] = {};
        int distinct = 0;
        for (size_t i = 0; i < n; ++i)
        {
            int32_t v = 0;
            memcpy(&v, blocks[i].data() + o, 4);
            if (v < 0 || v > 8) return false;
            if (!seen[v]) { ++distinct; seen[v] = 1; }
        }
        return distinct >= 2 && distinct <= 4;
    };
    const int known = (int)Off::OriginalTeamID;
    if (testa(known))
    {
        L("time: offset conhecido PlayerState+0x%X bateu\n", known);
        return known;
    }
    // scan completo: 0x300..fim do bloco, de 4 em 4
    const int tend = 0x300 + PS_BLOCK - 4;
    if (g_off.teamCursor >= tend) g_off.teamCursor = 0x300;
    int tried = 0;
    for (int o = g_off.teamCursor; o <= tend && tried < 200; o += 4, ++tried)
    {
        g_off.teamCursor = o + 4;
        if (testa(o))
        {
            L("time: descoberto PlayerState+0x%X\n", o);
            return o;
        }
    }
    // se o scan parcial nao achou, reinicia do zero e tenta o resto
    if (g_off.teamCursor > 0x300)
    {
        g_off.teamCursor = 0x300;
        for (int o = 0x300; o <= tend; o += 4)
        {
            if (testa(o))
            {
                L("time: descoberto (2a passada) PlayerState+0x%X\n", o);
                return o;
            }
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// ligacao actor -> PlayerState / RootComponent
// No client o PlayerState NAO expoe o pawn dos outros jogadores (so replica o
// nome/time), então a posição vem do actor: varre-se o nivel uma vez e casa-se
// actor.PlayerState com o PlayerArray.
// ---------------------------------------------------------------------------
struct ActorLink { uintptr_t actor = 0, root = 0, ps = 0; };
static std::vector<ActorLink> g_links;
static DWORD g_linksTick = 0;
static int g_linksScanned = 0;
// root que a camera esta "dentro": e o nosso proprio actor, sem chutar offset
static uintptr_t s_rootHint = 0;
// ultimo mundo que entregou jogadores: segura nele enquanto o menu faz o GWorld pular
static uintptr_t g_goodWorld = 0;

// def. depois de g_parts: poda caches enderecados por ACTOR que sairam da entity
// list (pawn destruido/morreu). Sem a poda, enderecos reciclados pelo UE serviam
// mesh/classe ANTIGOS para um joiner novo (oso/hero errado) e, com o tempo, o
// cache de 512 entradas lotava e players que entram depois nao ganhavam mesh.
static void PruneEntityCaches(const std::vector<ActorLink>& links);

// ---------------------------------------------------------------------------
// Medida por estagio do ciclo do leitor, em ms. Quatro QueryPerformanceCounter
// por ciclo (que roda a 33 ms) e nada mais — sem isto "o ESP esta pesado" nao
// tem resposta de ONDE vem o custo, e o custo real do leitor e o que o usuario
// sente no jogo inteiro, nao no painel.
enum { g_stgPre = 0, g_stgLinks, g_stgBlocks, g_stgPlayers, g_stgBones, g_stgN };
static double g_stg[g_stgN] = {};
// O ciclo roda a 30 Hz e a logagem a cada 4 s: mostrar so a ultima amostra
// escondia o pico (RefreshLinks, por exemplo, so trabalha 1 a cada 75 ciclos).
// g_stgMax guarda o pior ms dentro da janela de 4 s e e zerado ao logar.
static double g_stgMax[g_stgN] = {};
static LARGE_INTEGER g_stgFreq = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return f; }();
static inline double MsQ(const LARGE_INTEGER& a, const LARGE_INTEGER& b)
{
    return g_stgFreq.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 /
                                    (double)g_stgFreq.QuadPart : 0.0;
}
static inline void Stg(int i, const LARGE_INTEGER& a, const LARGE_INTEGER& b)
{
    const double v = MsQ(a, b);
    g_stg[i] = v;
    if (v > g_stgMax[i]) g_stgMax[i] = v;
}

// posicao do pawn proprio (guardada ao ler os jogadores) usada como referencia
// para achar a Location certa da camera: a camera fica perto de quem joga, e o
// bloco cru do CameraCache tem DOIS candidatos de 3 floats ambos plausiveis
// (rotacao valida + FOV 80) — so a distancia ao pawn desempata.
static Vec3 g_camRef{};
static bool g_camRefOk = false;

// Por que a varredura de entidades ABORTOU. Antes estes tres `return`s eram
// mudos: um offset morto (PersistentLevel / ULevel::Actors) derrubava o ESP
// inteiro sem nenhuma linha no log — so "jogadores=0" sem causa. Guarda o
// ultimo motivo e imprime no maximo 1x a cada 3 s (com contagem de ocorrencias).
static const char* g_bailWhat = "";
static uintptr_t g_bailOwner = 0, g_bailData = 0;
static int g_bailCount = 0, g_bailN = 0, g_bailMax = 0, g_bailCnt = 0;
static void LogBail(const char* what, uintptr_t owner, uintptr_t data, int count, int maxCount, int withData)
{
    g_bailWhat = what;
    g_bailOwner = owner;
    g_bailData = data;
    g_bailCnt = count;
    g_bailMax = maxCount;
    ++g_bailN;
    static DWORD t = 0;
    const DWORD now = GetTickCount();
    if (now - t < 3000) return;
    t = now;
    if (withData)
        L("links: BLOQUEIO %s  (level=0x%llX data=0x%llX count=%d max=%d) x%d — checa offset\n",
          what, (unsigned long long)owner, (unsigned long long)data, count, maxCount, g_bailN);
    else
        L("links: BLOQUEIO %s  (world=0x%llX level=0x%llX) x%d — checa offset\n",
          what, (unsigned long long)owner, (unsigned long long)data, g_bailN);
}

struct DirectSkyTarget {
    uintptr_t comp = 0;
    uint32_t  type = SKYHOOK_UE_SKY_ATMOSPHERE;
    int       off1 = 0, sz1 = 0;
    int       off2 = 0, sz2 = 0;
    int       offDens = 0, offMaxOp = 0, offStartDist = 0;
    bool      resolved = false;
};
static std::vector<DirectSkyTarget> g_skyTargets, s_skyAcc;

struct DirectSkyBackup {
    uintptr_t comp = 0;
    int       off1 = 0, sz1 = 0;
    int       off2 = 0, sz2 = 0;
    unsigned char orig1[24]{};
    unsigned char orig2[16]{};
    bool      has1 = false, has2 = false;
};
static std::vector<DirectSkyBackup> g_skyBackups;

static bool ReflFind(uintptr_t sampleObj, const char* prop, int& offOut, int* sizeOut);

static void ScanWorldSkyActor(uintptr_t a)
{
    if (s_skyAcc.size() >= SKYHOOK_MAX_SKY) return;
    const std::string cn = ClassName(a);
    std::string nm;
    if (g_namesOk)
    {
        int32_t nameIdx = 0;
        if (mrv::comm::try_read<int32_t>(a + 0x18, nameIdx) && nameIdx > 0)
            nm = GetName(nameIdx);
    }
    const auto has = [&](const char* sub) {
        return (!cn.empty() && cn.find(sub) != std::string::npos) ||
               (!nm.empty() && nm.find(sub) != std::string::npos);
    };

    uint32_t ty = 0;
    const char* compProp = nullptr;
    if (has("SkyAtmosphere")) {
        ty = SKYHOOK_UE_SKY_ATMOSPHERE;
        compProp = "SkyAtmosphereComponent";
    } else if (has("SkyLight")) {
        ty = SKYHOOK_UE_SKY_LIGHT;
        compProp = "LightComponent";
    } else if (has("ExponentialHeightFog")) {
        ty = 2; // HeightFog
        compProp = "Component";
    } else if (has("DirectionalLight")) {
        ty = 3; // DirectionalLight
        compProp = "LightComponent";
    } else if (has("SM_SkyBox") || has("SkyBox") || has("SkySphere") || has("SkyDome") || has("BP_FogSheet")) {
        ty = 4; // SkyMesh (scale -> 0 para esconder skybox/fogsheet)
        compProp = nullptr;
    } else {
        return;
    }

    uintptr_t comp = 0;
    int compOff = 0;
    if (ty == 4) {
        if (ReflFind(a, "StaticMeshComponent", compOff, nullptr) && compOff > 0)
            mrv::comm::try_read<uintptr_t>(a + compOff, comp);
        if (!PtrOk(comp))
            mrv::comm::try_read<uintptr_t>(a + Off::RootComponent, comp);
    } else {
        if (compProp && ReflFind(a, compProp, compOff, nullptr) && compOff > 0)
            mrv::comm::try_read<uintptr_t>(a + compOff, comp);
        if (!PtrOk(comp))
            mrv::comm::try_read<uintptr_t>(a + 0x0490, comp);
        if (!PtrOk(comp))
            mrv::comm::try_read<uintptr_t>(a + Off::RootComponent, comp);
    }
    if (!PtrOk(comp)) {
        L("sky-scan miss comp: actor=0x%llX nm='%s' cls='%s' compOff=0x%X\n",
          (unsigned long long)a, nm.c_str(), cn.c_str(), compOff);
        return;
    }

    for (const auto& ex : s_skyAcc) {
        if (ex.comp == comp) return;
    }
    DirectSkyTarget t{};
    t.comp = comp;
    t.type = ty;
    s_skyAcc.push_back(t);
    L("sky-scan hit: cls='%s' nm='%s' ty=%u comp=0x%llX (compOff=0x%X)\n",
      cn.c_str(), nm.c_str(), ty, (unsigned long long)comp, compOff);
}

static void RestoreSkyModDirect()
{
    for (const auto& b : g_skyBackups)
    {
        if (!PtrOk(b.comp)) continue;
        if (b.has1 && b.off1 > 0 && b.sz1 > 0 && b.sz1 <= 24)
            mrv::comm::write_buf(b.comp + b.off1, (void*)b.orig1, (DWORD)b.sz1);
        if (b.has2 && b.off2 > 0 && b.sz2 > 0 && b.sz2 <= 16)
            mrv::comm::write_buf(b.comp + b.off2, (void*)b.orig2, (DWORD)b.sz2);
    }
    g_skyBackups.clear();
}

static void ApplySkyModDirect()
{
    static bool s_wasOn = false;
    static ULONGLONG s_lastWrite = 0;
    static float s_lastRgb[3] = { -1.f, -1.f, -1.f };
    static float s_lastInt = -1.f;
    static size_t s_lastCnt = 0;

    if (!g_cfg.skyMod)
    {
        if (s_wasOn)
        {
            RestoreSkyModDirect();
            s_wasOn = false;
        }
        return;
    }
    s_wasOn = true;
    if (g_skyTargets.empty()) return;

    const ULONGLONG now = GetTickCount64();
    const bool changed = (fabsf(g_colSky.x - s_lastRgb[0]) > 0.002f ||
                          fabsf(g_colSky.y - s_lastRgb[1]) > 0.002f ||
                          fabsf(g_colSky.z - s_lastRgb[2]) > 0.002f ||
                          fabsf(g_cfg.skyIntensity - s_lastInt) > 0.005f ||
                          g_skyTargets.size() != s_lastCnt);
    if (!changed && now - s_lastWrite < 500) return;

    s_lastWrite = now;
    s_lastRgb[0] = g_colSky.x; s_lastRgb[1] = g_colSky.y; s_lastRgb[2] = g_colSky.z;
    s_lastInt = g_cfg.skyIntensity;
    s_lastCnt = g_skyTargets.size();

    const float mult = g_cfg.skyIntensity > 0.01f ? g_cfg.skyIntensity : 1.0f;
    const float linCol[4] = { g_colSky.x * mult, g_colSky.y * mult, g_colSky.z * mult, 1.0f };
    const auto clampByte = [](float v) -> unsigned char {
        int iv = (int)(v * 255.f + 0.5f);
        return (unsigned char)(iv < 0 ? 0 : (iv > 255 ? 255 : iv));
    };
    const unsigned char bgraCol[4] = {
        clampByte(g_colSky.z), clampByte(g_colSky.y), clampByte(g_colSky.x), 255
    };

    for (auto& t : g_skyTargets)
    {
        if (!PtrOk(t.comp)) continue;
        if (!t.resolved)
        {
            t.resolved = true;
            if (t.type == SKYHOOK_UE_SKY_ATMOSPHERE)
        {
            static constexpr uint32_t kRayleighOffsets[] = { 0x048C, 0x0488, 0x0490, 0x0484 };
            static constexpr uint32_t kLuminanceOffsets[] = { 0x04F0, 0x04E8, 0x04F4, 0x04EC };
            bool foundRayleigh = false;
            bool foundLuminance = false;
            for (uint32_t off : kRayleighOffsets) {
                if (ReflFind(t.comp, "RayleighScattering", t.off1, &t.sz1)) { foundRayleigh = true; break; }
                t.off1 = off; t.sz1 = 16;
            }
            if (!foundRayleigh) t.off1 = 0x048C, t.sz1 = 16;
            for (uint32_t off : kLuminanceOffsets) {
                if (ReflFind(t.comp, "SkyLuminanceFactor", t.off2, &t.sz2)) { foundLuminance = true; break; }
                t.off2 = off; t.sz2 = 16;
            }
            if (!foundLuminance) t.off2 = 0x04F0, t.sz2 = 16;
        }
        else if (t.type == SKYHOOK_UE_SKY_LIGHT)
        {
            static constexpr uint32_t kLowerHemiOffsets[] = { 0x04C8, 0x04C4, 0x04D0, 0x04D4 };
            bool found = false;
            for (uint32_t off : kLowerHemiOffsets) {
                if (ReflFind(t.comp, "LowerHemisphereColor", t.off1, &t.sz1)) { found = true; break; }
                t.off1 = off; t.sz1 = 16;
            }
            if (!found) t.off1 = 0x04C8, t.sz1 = 16;
            ReflFind(t.comp, "LightColor", t.off2, &t.sz2);
        }
            else if (t.type == 2) // HeightFog
            {
                if (!ReflFind(t.comp, "FogInscatteringLuminance", t.off1, &t.sz1) &&
                    !ReflFind(t.comp, "FogInscatteringColor", t.off1, &t.sz1)) {
                    t.off1 = 0x360; t.sz1 = 16; // medido ao vivo em fog+0x360
                }
                ReflFind(t.comp, "DirectionalInscatteringLuminance", t.off2, &t.sz2);
                if (!ReflFind(t.comp, "FogDensity", t.offDens, nullptr))
                    ReflFind(t.comp, "FogData", t.offDens, nullptr);
                ReflFind(t.comp, "FogMaxOpacity", t.offMaxOp, nullptr);
                ReflFind(t.comp, "StartDistance", t.offStartDist, nullptr);
            }
            else if (t.type == 3) // DirectionalLight
            {
                ReflFind(t.comp, "LightColor", t.off1, &t.sz1);
            }
            else if (t.type == 4) // SkyMesh
            {
                t.off1 = Off::RelativeScale3D;
                t.sz1 = 24;
            }
        }

        DirectSkyBackup* bk = nullptr;
        for (auto& b : g_skyBackups) { if (b.comp == t.comp) { bk = &b; break; } }
        if (!bk && g_skyBackups.size() < SKYHOOK_MAX_SKY)
        {
            DirectSkyBackup nb{};
            nb.comp = t.comp;
            nb.off1 = t.off1; nb.sz1 = t.sz1;
            nb.off2 = t.off2; nb.sz2 = t.sz2;
            if (nb.off1 > 0 && nb.sz1 > 0 && nb.sz1 <= 24)
                nb.has1 = mrv::comm::read_buf(t.comp + nb.off1, nb.orig1, (DWORD)nb.sz1);
            if (nb.off2 > 0 && nb.sz2 > 0 && nb.sz2 <= 16)
                nb.has2 = mrv::comm::read_buf(t.comp + nb.off2, nb.orig2, (DWORD)nb.sz2);
            g_skyBackups.push_back(nb);
        }

        bool w1 = false, w2 = false;
        if (t.type == 2) {
            if (t.offDens > 0) { float d = 0.045f; mrv::comm::write_buf(t.comp + t.offDens, &d, 4); }
            if (t.offMaxOp > 0) { float mo = 1.0f; mrv::comm::write_buf(t.comp + t.offMaxOp, &mo, 4); }
            if (t.offStartDist > 0) { float sd = 8500.0f; mrv::comm::write_buf(t.comp + t.offStartDist, &sd, 4); }
        }
        if (t.type == 4 && t.off1 > 0 && t.sz1 == 24) {
            double zeroSc[3] = { 0.0, 0.0, 0.0 };
            w1 = mrv::comm::write_buf(t.comp + t.off1, zeroSc, sizeof(zeroSc));
            if (ClassName(t.comp).find("StaticMesh") != std::string::npos) {
                uintptr_t sp = 0;
                if (mrv::comm::try_read<uintptr_t>(t.comp + 0x6B0, sp) && PtrOk(sp)) {
                    uint32_t z32 = 0;
                    float zf = 0.0f;
                    mrv::comm::write_buf(sp + 0x58, &z32, 4);
                    mrv::comm::write_buf(sp + 0x170, &zf, 4);
                }
            }
        } else if (t.off1 > 0 && t.sz1 == 16)
            w1 = mrv::comm::write_buf(t.comp + t.off1, (void*)linCol, 16);
        else if (t.off1 > 0 && t.sz1 == 4)
            w1 = mrv::comm::write_buf(t.comp + t.off1, (void*)bgraCol, 4);

        if (t.off2 > 0 && t.sz2 == 16)
            w2 = mrv::comm::write_buf(t.comp + t.off2, (void*)linCol, 16);
        else if (t.off2 > 0 && t.sz2 == 4)
            w2 = mrv::comm::write_buf(t.comp + t.off2, (void*)bgraCol, 4);

        // Marca bRenderStateDirty / bRenderDynamicDataDirty no UActorComponent
        {
            static int s_rsdOff = -1;
            static uint8_t s_rsdMask = 0;
            if (s_rsdOff == -1) {
                s_rsdOff = 0;
                int sz = 0;
                if (ReflFind(t.comp, "bRenderStateDirty", s_rsdOff, &sz) && s_rsdOff > 0) {
                    s_rsdMask = 0x01;
                }
            }
            if (s_rsdOff > 0 && s_rsdMask) {
                uint8_t cur = 0;
                if (mrv::comm::try_read<uint8_t>(t.comp + s_rsdOff, cur) && !(cur & s_rsdMask)) {
                    uint8_t nxt = cur | s_rsdMask;
                    mrv::comm::write_buf(t.comp + s_rsdOff, &nxt, 1);
                }
            }
        }

        static int s_skyLog = 0;
        if (s_skyLog < 8) {
            ++s_skyLog;
            L("sky-write: comp=0x%llX ty=%u off1=0x%X(%d) w1=%d | off2=0x%X(%d) w2=%d | rgb=(%.2f,%.2f,%.2f)*%.2f\n",
              (unsigned long long)t.comp, t.type, t.off1, t.sz1, (int)w1, t.off2, t.sz2, (int)w2,
              g_colSky.x, g_colSky.y, g_colSky.z, mult);
        }
    }
}

static void RefreshLinks(uintptr_t world)
{
    const DWORD now = GetTickCount();
    // A varredura e FEITA POR PARTES (kStep atores por chamada). Medido: uma
    // partida tem ~230 atores e o lote inteiro custava 15-20 ms de driver num
    // unico ciclo — o snapshot congelava esse tempo todo, e era isso que o
    // jogador sentia como 'travando' no meio da partida. Um passo de cada vez
    // distribui o mesmo trabalho por varios ciclos e publica o resultado so
    // quando a passada fecha (a lista antiga continua valendo ate la).
    static std::vector<uintptr_t> s_actors;
    static std::vector<ActorLink> s_acc;
    static size_t s_i = 0;
    const bool emVarredura = s_i > 0 && s_i < s_actors.size();

    // so marca o tick no SUCESSO: uma leitura falha no meio da troca de partida
    // nao podia adiar a proxima varredura por 2.5s (entity list velha por mais tempo)
    if (!emVarredura && g_linksTick && now - g_linksTick < 2500) return;

    uintptr_t level = 0;
    if (!mrv::comm::try_read<uintptr_t>(world + Off::PersistentLevel, level) || !PtrOk(level))
    {
        LogBail("PersistentLevel", world, level, 0, 0, 0);
        g_linksTick = GetTickCount() - 1500; s_i = 0; return;
    }
    uintptr_t data = 0; int32_t count = 0, maxCount = 0;
    mrv::comm::try_read<uintptr_t>(level + Off::Actors, data);
    mrv::comm::try_read<int32_t>(level + Off::Actors + 8, count);
    mrv::comm::try_read<int32_t>(level + Off::Actors + 12, maxCount);
    if (!PtrOk(data) || count <= 0 || count > 4000 || count > maxCount)
    {
        // e aqui que um offset ULevel::Actors morto aparece: o header lido vira
        // lixo e a varredura inteira falha SEM avisar — o ESP fica sem jogador
        // nenhum sem logar nada. Guarda a evidencia crua.
        LogBail("ULevel::Actors", level, data, (int)count, (int)maxCount, 1);
        g_linksTick = GetTickCount() - 1500; s_i = 0; return;
    }

    if (!emVarredura || (int)s_actors.size() != count)
    {
        s_actors.assign(count, 0);
        if (!mrv::comm::read_buf(data, s_actors.data(), (DWORD)(count * 8)))
        { g_linksTick = GetTickCount() - 1500; s_i = 0; return; }
        s_i = 0;
        s_acc.clear();
        s_skyAcc.clear();
    }
    g_linksTick = now;

    unsigned char blk[0x240];
    const size_t kStep = 32;
    const size_t endi = std::min<size_t>(s_actors.size(), s_i + kStep);
    for (size_t i = s_i; i < endi; ++i)
    {
        const uintptr_t a = s_actors[i];
        if (!PtrOk(a)) continue;
        ScanWorldSkyActor(a);
        // uma leitura cobre RootComponent (0x500) ate PlayerState (0x728)
        if (!mrv::comm::read_buf(a + Off::RootComponent, blk, sizeof(blk))) continue;
        ActorLink l;
        memcpy(&l.root, blk, 8);
        memcpy(&l.ps, blk + (Off::PlayerState - Off::RootComponent), 8);
        l.actor = a;
        if (!PtrOk(l.root) || !PtrOk(l.ps)) continue;
        s_acc.push_back(l);
    }
    s_i = endi;
    g_linksScanned = (int)s_actors.size();
    if (s_i < s_actors.size()) return;   // passada incompleta: fica a lista anterior
    s_i = 0;
    std::vector<ActorLink> out = std::move(s_acc);
    s_acc.clear();
    if (!s_skyAcc.empty())
    {
        g_skyTargets = std::move(s_skyAcc);
    }
    else
    {
        // Em UE5 (Marvel Rivals), SkyAtmosphere/SkyLight/Fog costumam ficar em sub-levels (UWorld::Levels)
        static ULONGLONG s_lastSubScan = 0;
        const ULONGLONG nowSub = GetTickCount64();
        if (nowSub - s_lastSubScan >= 4000)
        {
            s_lastSubScan = nowSub;
            int levelsOff = 0;
            if (ReflFind(world, "Levels", levelsOff, nullptr) && levelsOff > 0)
            {
                uintptr_t lvData = 0; int32_t lvCnt = 0;
                if (mrv::comm::try_read<uintptr_t>(world + levelsOff, lvData) && PtrOk(lvData) &&
                    mrv::comm::try_read<int32_t>(world + levelsOff + 8, lvCnt) && lvCnt > 0 && lvCnt < 128)
                {
                    std::vector<uintptr_t> lvs(lvCnt, 0);
                    if (mrv::comm::read_buf(lvData, lvs.data(), (DWORD)(lvCnt * 8)))
                    {
                        for (int li = 0; li < lvCnt && s_skyAcc.size() < SKYHOOK_MAX_SKY; ++li)
                        {
                            uintptr_t lv = lvs[li];
                            if (!PtrOk(lv) || lv == level) continue;
                            uintptr_t aData = 0; int32_t aCnt = 0;
                            if (!mrv::comm::try_read<uintptr_t>(lv + Off::Actors, aData) || !PtrOk(aData)) continue;
                            if (!mrv::comm::try_read<int32_t>(lv + Off::Actors + 8, aCnt) || aCnt <= 0 || aCnt > 4000) continue;
                            std::vector<uintptr_t> acts(aCnt, 0);
                            if (!mrv::comm::read_buf(aData, acts.data(), (DWORD)(aCnt * 8))) continue;
                            for (int ai = 0; ai < aCnt && s_skyAcc.size() < SKYHOOK_MAX_SKY; ++ai)
                            {
                                if (PtrOk(acts[ai])) ScanWorldSkyActor(acts[ai]);
                            }
                        }
                        if (!s_skyAcc.empty())
                            g_skyTargets = std::move(s_skyAcc);
                        L("sky-sublevels: scanned %d levels, targets=%zu\n", lvCnt, g_skyTargets.size());
                    }
                }
            }
        }
    }
    s_skyAcc.clear();
    if (!out.empty())
    {
        // delta real da entity list (debug print: quem ENTROU e quem SAIU)
        int add = 0, rem = 0;
        for (const auto& n : out) {
            bool achou = false;
            for (const auto& o : g_links) if (o.ps == n.ps) { achou = true; break; }
            if (!achou) ++add;
        }
        for (const auto& o : g_links) {
            bool achou = false;
            for (const auto& n : out) if (o.ps == n.ps) { achou = true; break; }
            if (!achou) ++rem;
        }
        g_links = std::move(out);
        PruneEntityCaches(g_links);
        L("links: %d atores varridos, %d com PlayerState (+%d -%d)\n",
          count, (int)g_links.size(), add, rem);
    }
    else
    {
        // varredura deu 0 com PlayerState: em transicao — mantem a lista anterior
        // (entity velha de 2.5s vale mais que nenhuma) e re-tenta em 1s
        g_linksTick = now - 1500;
        L("links: varredura vazia (%d atores) — mantendo %d anteriores\n",
          count, (int)g_links.size());
    }
}

// o PlayerState que o MEU controller aponta: varre o bloco do controller e ve
// qual membro do array aparece la dentro. Sem chute de offset.
static uintptr_t FindMyPS(uintptr_t pc, const std::vector<uintptr_t>& els)
{
    static unsigned char pb[0xA00];
    if (!PtrOk(pc) || els.empty()) return 0;
    if (!mrv::comm::read_buf(pc + 0x200, pb, sizeof(pb))) return 0;
    for (size_t i = 0; i < els.size(); ++i)
    {
        if (!PtrOk(els[i])) continue;
        for (int o = 0; o + 8 <= 0xA00; o += 8)
        {
            uintptr_t v = 0;
            memcpy(&v, pb + o, 8);
            if (v == els[i]) return els[i];
        }
    }
    return 0;
}

// ---------------------------------------------------------------------------
// ciclo de leitura
// ---------------------------------------------------------------------------
static bool RootWorldPos(uintptr_t root, Vec3& out)
{
    unsigned char pb[0x40] = {};
    if (!root || !mrv::comm::read_buf(root + g_off.rootPos - 0x20, pb, sizeof(pb))) return false;
    Vec3 t{};
    memcpy(&t, pb + 0x20, 24);
    if (!SanePos(t)) return false;
    out = t;
    return true;
}

// ---------------------------------------------------------------------------
// OSSOS REAIS — nada proporcional/inventado aqui. O componente Mesh e achado
// pela CLASSE decodificada do ponteiro; o array de transforms pela forma TArray
// {ptr,num,max} + geometria (quaternio unitario em todos os ossos e spread de Z
// do corpo); a hierarquia pelo BoneTree (pai sempre < filho, raiz = -1).
// ---------------------------------------------------------------------------
static bool HeapPtr(uintptr_t v)
{
    return v > 0x10000000ull && v < 0x7FFFFFFFFFFFull && (v & 7ull) == 0;
}

// ---------------------------------------------------------------------------
// RESOLVER POR REFLEXAO DO PROCESSO VIVO
//
// Em vez de confiar em offset compilado (ou em dump de outra versao — o
// GObjects-Dump S10.5 ja esta DESLOCADO: SpawnedAttributes 0x3DC8 no dump,
// 0x3E80 no vivo), le a tabela de propriedades da propria UClass em memoria:
//   UStruct::ChildProperties = class+0x80
//   FField::Next             = node+0x18
//   FField::Owner            = node+0x10  (A CLASSE QUE POSSUI o campo, NAO o tipo)
//   FProperty::type          = node+0x80  (UClass* p/ objeto, UScriptStruct* p/ struct)
//   FField::Name             = node+0x20   (FName de 16 bytes nesta build)
//   FProperty::Offset_Internal= node+0x44
//   FProperty::ElementSize   = node+0x34
//   FStructBaseChain         = class+0x38 (TArray data / num em +0x40) ->
//     cada elemento e &ancestral+0x38, entao a cadeia de pais tambem sai daqui.
// Esses numeros sao ABI do motor (mudam com a VERSAO da UE, nao com patch do
// jogo). Por isso tudo e validado ao ler: so aceitamos uma lista cujos nos
// tem nome decodificavel e offset plausivel; se a reflexao falhar, o chamador
// cai no scanner estrutural que ja existe. Assim o offset de membro passa a
// vir do que o jogo tem AGORA, nao do que alguem chutou semana passada.
// ---------------------------------------------------------------------------
struct RProp
{
    std::string name, type;
    uint32_t off = 0, size = 0;
    uintptr_t node = 0, typeObj = 0;
};

static bool ReflReadProps(uintptr_t cls, std::vector<RProp>& out)
{
    uintptr_t cur = 0;
    if (!cls || !mrv::comm::try_read<uintptr_t>(cls + 0x80, cur) || !HeapPtr(cur)) return false;
    for (int i = 0; i < 300 && HeapPtr(cur); ++i)
    {
        unsigned char b[0x50] = {};
        // 0x50 e o cabecalho minimo (nome/off/size/next/field-class). Se mesmo assim
        // cair, insiste 2x: a pagina de um no recem-tocado pelo GC do UE5 responde
        // na chamada seguinte na maioria das vezes, e quebrar aqui truncava a lista
        // — o campo procurado ficava "nao existe" para o ESP inteiro.
        int tenta = 0;
        while (!RB(cur, b, sizeof(b)))
        {
            if (++tenta >= 3) break;
            Sleep(1);
        }
        if (tenta >= 3) break;
        RProp p;
        p.node = cur;
        memcpy(&p.size, b + 0x34, 4);
        memcpy(&p.off, b + 0x44, 4);
        memcpy(&p.typeObj, b + 0x48, 8);
        uintptr_t nx = 0; memcpy(&nx, b + 0x18, 8);
        p.name = NameAt(cur + 0x20);
        if (HeapPtr(p.typeObj))
        {
            p.type = NameAt(p.typeObj + 0x20);
            if (p.type.empty()) p.type = NameAt(p.typeObj + 0x18);
        }
        if (p.name.empty() || p.off > 0x40000) return !out.empty();  // lista acabada/lixo
        out.push_back(std::move(p));
        cur = nx;
        if (!cur) break;
    }
    return !out.empty();
}

// classe + pais (dedup); devolve tambem o total de propriedades lidas
static std::vector<uintptr_t> ReflChain(uintptr_t cls)
{
    std::vector<uintptr_t> out;
    if (!cls) return out;
    out.push_back(cls);
    uintptr_t data = 0; int32_t num = 0;
    if (mrv::comm::try_read<uintptr_t>(cls + 0x38, data) && HeapPtr(data))
    {
        mrv::comm::try_read<int32_t>(cls + 0x40, num);
        if (num >= 1 && num <= 24)
        {
            for (int i = 0; i < num; ++i)
            {
                uintptr_t e = 0;
                if (!mrv::comm::try_read<uintptr_t>(data + (uintptr_t)i * 8, e) || !HeapPtr(e) || e < 0x38)
                    continue;
                const uintptr_t c = e - 0x38;
                if (c != cls && std::find(out.begin(), out.end(), c) == out.end()) out.push_back(c);
            }
        }
    }
    return out;
}

// Cache das correntes de propriedades por classe. Cada ReflFind refaz a cadeia
// inteira (centenas de leituras pelo driver) e o leitor chama isto a 30 Hz: foi
// isto que apareceu no medidor como 'ciclo 23 ms'. As FField de uma UClass viva
// nao se reorganizam em jogo, entao guardar a lista por um curto TTL mantem a
// reflexao responsiva (se um patch/reload mover algo, o TTL limpa e a proxima
// leitura re-mede) sem pagar a varredura de novo em cada ciclo.
static std::unordered_map<uintptr_t, std::pair<ULONGLONG, std::vector<RProp>>> g_reflCache;

static bool ReflPropsOf(uintptr_t cls, const std::vector<RProp>** out)
{
    if (!HeapPtr(cls)) return false;
    const ULONGLONG now = GetTickCount64();
    auto it = g_reflCache.find(cls);
    if (it != g_reflCache.end() && now - it->second.first < 8000)
    {
        *out = &it->second.second;
        return !it->second.second.empty();
    }
    if (g_reflCache.size() > 96) g_reflCache.clear();
    std::vector<RProp> v;
    ReflReadProps(cls, v);
    auto& slot = g_reflCache[cls];
    slot.first = now;
    slot.second = std::move(v);
    *out = &slot.second;
    return !slot.second.empty();
}

static bool ReflFind(uintptr_t sampleObj, const char* prop, int& offOut, int* sizeOut = nullptr)
{
    const uintptr_t cls = 0;
    uintptr_t c = 0;
    if (!sampleObj || !mrv::comm::try_read<uintptr_t>(sampleObj + 0x10, c) || !HeapPtr(c)) return false;
    (void)cls;
    for (uintptr_t k : ReflChain(c))
    {
        const std::vector<RProp>* ps = nullptr;
        if (!ReflPropsOf(k, &ps)) continue;
        for (const RProp& p : *ps)
        {
            if (p.name == prop)
            {
                offOut = (int)p.off;
                if (sizeOut) *sizeOut = (int)p.size;
                return true;
            }
        }
    }
    return false;
}

// sub-membro de um struct (ex: FTransform::Translation dentro de ComponentToWorld)
static bool ReflFindInStruct(uintptr_t sampleObj, const char* prop, const char* sub, int& offOut)
{
    int base = 0;
    if (!ReflFind(sampleObj, prop, base)) return false;
    uintptr_t c = 0;
    if (!mrv::comm::try_read<uintptr_t>(sampleObj + 0x10, c) || !HeapPtr(c)) return false;
    for (uintptr_t k : ReflChain(c))
    {
        const std::vector<RProp>* ps = nullptr;
        if (!ReflPropsOf(k, &ps)) continue;
        for (const RProp& p : *ps)
        {
            if (p.name != prop) continue;
            // o UScriptStruct do tipo mora num dos ponteiros do no
            unsigned char b[0x90] = {};
            if (!RB(p.node, b, sizeof(b)))
            {
                // No ilegivel em 0x90 nao e fim do mundo: o FField e pequeno e o
                // ultimo da pagina faz a leitura invadir memoria ainda nao comitada.
                // Cai para o cabecalho (ate +0x50) mais o ponteiro de tipo em +0x80
                // lido a parte — era isso que perdia FTransform::Translation no ESP.
                if (!RB(p.node, b, 0x50)) return false;
                uintptr_t tp80 = 0;
                if (mrv::comm::try_read<uintptr_t>(p.node + 0x80, tp80)) memcpy(b + 0x80, &tp80, 8);
            }
            // O FField do TIPO mora em node+0x80 (MEDIDO com probe_reflect --props:
            // 'PhysicsVolume' tem a UClass do volume la; 'RelativeLocation' tem a
            // UScriptStruct Vector). Em +0x10 esta o DONO do campo, que nao e o
            // tipo — a varredura antiga comecava em 0x48 e nunca chegava a 0x80,
            // entao FTransform::Translation & cia falhavam sempre. Vara do slot
            // conhecido para o geral, com a tag de ponteiro limpa.
            for (int o = 0x80; o >= 0x28; o -= 8)
            {
                uintptr_t v = 0; memcpy(&v, b + o, 8);
                v = v >= 8 ? (v & ~7ull) : 0;
                if (!HeapPtr(v) || ClassName(v).find("ScriptStruct") == std::string::npos) continue;
                const std::vector<RProp>* sps = nullptr;
                if (!ReflPropsOf(v, &sps)) continue;
                for (const RProp& q : *sps)
                {
                    if (q.name != sub) continue;
                    offOut = base + (int)q.off;
                    return true;
                }
                return false;
            }
            return false;
        }
    }
    return false;
}

// Um objeto E um PlayerState quando a propria UClass dele (ou qualquer avo da
// cadeia) tem 'PlayerState' no nome. Medido ao vivo: no lobby o TArray escolhido
// em GameState+0x620 estava cheio de UClass (o primeiro era a classe
// 'SceneComponent'), e como a validacao antiga olhava so 'PtrOk' + nome em
// +0x7C0, o ESP adotava aquilo como PlayerArray e derrubava o 0x720 certo da
// partida. Checar a classe ao vivo e o que nao quebra em patch.
static std::vector<std::pair<uintptr_t, bool>> g_psClsCache;
static bool ObjIsPlayerState(uintptr_t o)
{
    uintptr_t cls = 0;
    if (!o || !mrv::comm::try_read<uintptr_t>(o + 0x10, cls) || !HeapPtr(cls)) return false;
    for (const auto& e : g_psClsCache) if (e.first == cls) return e.second;
    bool ok = false;
    std::string nome;
    for (uintptr_t k : ReflChain(cls))
    {
        const std::string n = NameAt(k + 0x18);
        if (k == cls) nome = n;
        if (n.find("PlayerState") != std::string::npos) { ok = true; break; }
    }
    if (g_psClsCache.size() > 64) g_psClsCache.clear();
    g_psClsCache.push_back({ cls, ok });
    return ok;
}

static bool QuatUnit(const unsigned char* p, int unit)
{
    double q[4] = {};
    for (int k = 0; k < 4; ++k)
    {
        if (unit == 8) { double d = 0; memcpy(&d, p + k * 8, 8); q[k] = d; }
        else { float f = 0; memcpy(&f, p + k * 4, 4); q[k] = f; }
    }
    const double n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    return n > 0.90 && n < 1.10;
}

static double ReadScalar(const unsigned char* p, int unit)
{
    if (unit == 8) { double d = 0; memcpy(&d, p, 8); return d; }
    float f = 0; memcpy(&f, p, 4); return f;
}

static Vec3 QuatRotate(const double* q, const Vec3& v)
{
    const double qx = q[0], qy = q[1], qz = q[2], qw = q[3];
    const double cx = 2.0 * (qy * v.z - qz * v.y);
    const double cy = 2.0 * (qz * v.x - qx * v.z);
    const double cz = 2.0 * (qx * v.y - qy * v.x);
    Vec3 out;
    out.x = v.x + qw * cx + (qy * cz - qz * cy);
    out.y = v.y + qw * cy + (qz * cx - qx * cz);
    out.z = v.z + qw * cz + (qx * cy - qy * cx);
    return out;
}

static std::vector<std::pair<uintptr_t, std::string>> g_clsCache;

static std::string ClassOfCached(uintptr_t p)
{
    for (const auto& e : g_clsCache) if (e.first == p) return e.second;
    const std::string cn = ClassName(p);
    if (g_clsCache.size() > 8000) g_clsCache.clear();
    g_clsCache.push_back({ p, cn });
    return cn;
}

// ---------------------------------------------------------------------------
// COMPONENTES DO ACTOR — a lista do proprio actor (TArray<UActorComponent*>),
// achada pela forma {ptr,num,max} + validacao de que os elementos sao objetos
// de componente pelas CLASSES decodificadas. Sem essa lista nao existe osso,
// hitbox nem attribute set legitimos.
// ---------------------------------------------------------------------------
struct ActorParts
{
    uintptr_t actor = 0;
    int listOff = -1;                                     // actor+0x? -> lista
    uintptr_t mesh = 0;                                   // SkeletalMeshComponent principal
    std::string meshCls;
    std::vector<uintptr_t> meshes;                        // todos os candidatos SkeletalMesh/ChildActor
    std::vector<std::pair<uintptr_t, std::string>> hits;  // hitboxes reais ("Hit*")
    std::vector<std::pair<uintptr_t, std::string>> comps; // tudo (ptr, classe)
};
static std::vector<ActorParts> g_parts;

static bool IsCompCls(const std::string& cn)
{
    return cn.find("Component") != std::string::npos || cn.rfind("Hit", 0) == 0;
}

// `why` (opcional) devolve o motivo da rejeicao — o log de auditoria precisa
// saber SE o candidato era uma lista boa que falhou num detalhe, ou lixo puro.
static bool ReadCompList(uintptr_t owner, int off,
                         std::vector<std::pair<uintptr_t, std::string>>& out,
                         const char** why = nullptr)
{
    auto fail = [&](const char* w) { out.clear(); if (why) *why = w; return false; };
    unsigned char hdr[0x18] = {};
    if (!RB(owner + off, hdr, sizeof(hdr))) return fail("cabecalho ilegivel");
    uintptr_t d = 0; int32_t n = 0, mx = 0;
    memcpy(&d, hdr, 8); memcpy(&n, hdr + 8, 4); memcpy(&mx, hdr + 12, 4);
    if (!HeapPtr(d) || n < 3 || n > 256 || mx < n || mx > 1024) return fail("header invalido");
    std::vector<unsigned char> all((size_t)n * 8);
    if (!RB(d, all.data(), (DWORD)all.size())) return fail("array ilegivel");
    int comps = 0, named = 0;
    for (int i = 0; i < n; ++i)
    {
        uintptr_t p = 0; memcpy(&p, all.data() + (size_t)i * 8, 8);
        if (!HeapPtr(p)) return fail("elemento nao e ponteiro");
        const std::string cn = ClassOfCached(p);
        // um elemento com nome ilegivel NAO derruba mais a lista inteira: a
        // build nova tem componente cujo FName nao decodifica e o scan caia
        // fora do TArray real (lista=0xFFFFFFFF, sem mesh, sem osso).
        if (!cn.empty()) { ++named; if (IsCompCls(cn)) ++comps; }
        out.push_back({ p, cn });
    }
    if (named * 3 < n * 2) return fail("mais de 1/3 sem nome de classe");
    if (comps * 3 < n * 2) return fail("mais de 1/3 nao e componente");
    if (why) *why = "";
    return true;
}

// Procura em um intervalo do objeto um ponteiro cujo nome de classe contenha um
// dos substrings pedidos. Valida pelo NOME, nao por HeapPtr: quando o offset do
// SDK morre, +0x708 devolve um ponteiro de heap qualquer que passa no teste de
// forma e o codigo parava ali achando que achou o mesh.
static bool ScanClass(uintptr_t obj, int from, int to,
                      std::initializer_list<const char*> needles,
                      uintptr_t& outPtr, int& outOff, std::string* outCls = nullptr)
{
    for (int o = from; o + 8 <= to; o += 8)
    {
        uintptr_t p = 0;
        if (!RB(obj + o, &p, 8) || !HeapPtr(p)) continue;
        const std::string cn = ClassName(p);
        if (cn.empty()) continue;
        for (const char* nd : needles)
            if (cn.find(nd) != std::string::npos)
            {
                outPtr = p; outOff = o;
                if (outCls) *outCls = cn;
                return true;
            }
    }
    return false;
}

static bool ClsHas(uintptr_t o, std::initializer_list<const char*> needles, std::string* outCls = nullptr)
{
    const std::string cn = ClassName(o);
    if (outCls) *outCls = cn;
    if (cn.empty()) return false;
    for (const char* nd : needles)
        if (cn.find(nd) != std::string::npos) return true;
    return false;
}

// Varre o bloco de propriedades do objeto procurando um TArray<T*> de
// componentes. `why` diz o que matou o ultimo candidato.
static bool ScanListAt(uintptr_t owner, int lo, int span,
                       int& listOffOut,
                       std::vector<std::pair<uintptr_t, std::string>>& compsOut,
                       std::string* whyOut = nullptr)
{
    std::vector<unsigned char> blk((size_t)span, 0);
    const DWORD got = RB_upto(owner + lo, blk.data(), (DWORD)span);
    if (got < 0x18) return false;
    const char* last = "";
    for (int o = 0; o + 0x18 <= (int)got; o += 8)
    {
        uintptr_t d = 0; int32_t n = 0;
        memcpy(&d, blk.data() + o, 8); memcpy(&n, blk.data() + o + 8, 4);
        if (!HeapPtr(d) || n < 3 || n > 256) continue;
        std::vector<std::pair<uintptr_t, std::string>> out;
        const char* w = "";
        if (!ReadCompList(owner, lo + o, out, &w))
        {
            last = w;
            continue;
        }
        listOffOut = lo + o;
        compsOut = std::move(out);
        if (whyOut) whyOut->clear();
        return true;
    }
    if (whyOut) *whyOut = last;
    return false;
}

// Procura a SkeletalMeshComponent DENTRO de um objeto (child actor). Aceita so
// classe de mesh esqueletico: "StaticMeshComponent" e sempre uma arma/prop do
// cenario e passou no teste burrico de conter "Mesh".
static uintptr_t MeshInChild(uintptr_t child, std::string& mcn, int& meshOff)
{
    mcn.clear(); meshOff = -1;
    if (!HeapPtr(child)) return 0;
    auto aceita = [](const std::string& cn) -> bool
    {
        if (cn.empty()) return false;
        if (cn.find("Skeletal") != std::string::npos) return true;
        if (cn.find("Skinned") != std::string::npos) return true;
        if (cn.find("Mesh") != std::string::npos && cn.find("Static") == std::string::npos) return true;
        return false;
    };
    // (a) offsets fixos: 0x708 (SDK antigo), 0x798 (ACharacter::Mesh do proprio
    //     offsets.hpp) e os vizinhos — todos validados PELA CLASSE.
    for (int off : { 0x708, 0x798, 0x7A0, 0x790, 0x788, 0x700, 0x710, 0x718, 0x720, 0x6F0, 0x6E0 })
    {
        uintptr_t m = 0;
        if (!RB(child + off, &m, 8) || !HeapPtr(m)) continue;
        const std::string cn = ClassName(m);
        if (aceita(cn)) { mcn = cn; meshOff = off; return m; }
    }
    // (b) varredura por classe no bloco de propriedades
    uintptr_t m = 0; int off = -1; std::string cn;
    if (ScanClass(child, 0x540, 0xC00, { "SkeletalMesh", "SkinnedMesh", "MarvelSkeletalMesh" }, m, off, &cn))
    {
        mcn = cn; meshOff = off; return m;
    }
    // (c) lista de componentes do proprio child
    int lo = -1;
    std::vector<std::pair<uintptr_t, std::string>> cl;
    if (ScanListAt(child, 0x20, 0xC00, lo, cl))
    {
        for (const auto& c : cl)
            if (aceita(c.second)) { mcn = c.second; meshOff = -1; return c.first; }
        L("child-actor: lista do child (lista=0x%X, %d comps) nao tem mesh esqueletico\n",
          lo, (int)cl.size());
    }
    return 0;
}

// Cadeia ChildActorComponent -> ChildActor -> Mesh.
//
// O offset 0x340 (UChildActorComponent::ChildActor) ESTA CORRETO: o valor ali e
// uma instancia de classe BP tipo '4016000_ChildBP_C' — nome que NAO contem
// "Actor"/"Character", entao a validacao antiga por substring rejeitava o certo
// e aceitava o PONTEIRO DE OWNER (comp+0x3A8/0x428 -> classe do proprio
// personagem), de onde saia um StaticMesh de arma. Ordem aqui e a garantia:
// 0x340 primeiro, o resto so se ele nao entregar mesh esqueletico.
static uintptr_t MeshViaChild(uintptr_t cac, std::string& mcn,
                              int& childOff, int& meshOff, std::string& childCls)
{
    childOff = -1; meshOff = -1; mcn.clear(); childCls.clear();
    if (!HeapPtr(cac)) return 0;

    std::vector<std::pair<int, uintptr_t>> cands;
    uintptr_t c = 0;
    if (RB(cac + 0x340, &c, 8) && HeapPtr(c)) cands.push_back({ 0x340, c });
    uintptr_t s = 0; int so = -1;
    if (ScanClass(cac, 0x260, 0x480, { "Actor", "Character", "Pawn" }, s, so))
    {
        bool dup = false;
        for (const auto& cd : cands) if (cd.second == s) dup = true;
        if (!dup) cands.push_back({ so, s });
    }

    std::string c340;
    {
        uintptr_t v = 0;
        if (RB(cac + 0x340, &v, 8)) c340 = ClassName(v);
    }

    for (const auto& cd : cands)
    {
        std::string cls = ClassName(cd.second);
        int mo = -1; std::string mcls;
        const uintptr_t mesh = MeshInChild(cd.second, mcls, mo);
        if (mesh)
        {
            childOff = cd.first; childCls = cls;
            meshOff = mo; mcn = mcls;
            return mesh;
        }
        if (childOff < 0) { childOff = cd.first; childCls = cls; }
    }
    L("child-actor: sem mesh esqueletico (comp+0x340='%s', %d candidatos a child)\n",
      c340.c_str(), (int)cands.size());
    return 0;
}

static void BuildParts(ActorParts& np)
{
    // 1) a lista de componentes do actor — range EXPANDIDO 0x20..0xC00, leitura
    //    tolerante a chunk ilegivel (RB_upto) e sem abortar por 1 nome ruim.
    std::string listWhy;
    if (!ScanListAt(np.actor, 0x20, 0xC00, np.listOff, np.comps, &listWhy))
    {
        static int s_whyN = 0;
        if (!listWhy.empty() && s_whyN < 3)
        {
            ++s_whyN;
            L("lista: nenhum TArray de componentes aceito no actor (ultimo candidato: %s)\n",
              listWhy.c_str());
        }
    }
    // 2) fallback: ponteiros de componente espalhados no bloco de propriedades
    if (np.comps.empty())
    {
        const int lo2 = 0x180, span2 = 0x1480;
        std::vector<unsigned char> b2((size_t)span2, 0);
        if (RB(np.actor + lo2, b2.data(), (DWORD)b2.size()))
            for (int o = 0; o + 8 <= span2; o += 8)
            {
                uintptr_t p = 0; memcpy(&p, b2.data() + o, 8);
                if (!HeapPtr(p)) continue;
                const std::string cn = ClassOfCached(p);
                if (cn.empty() || !IsCompCls(cn)) continue;
                np.comps.push_back({ p, cn });
            }
    }
    auto addMesh = [&](uintptr_t m, const std::string& mcls) {
        if (!HeapPtr(m)) return;
        for (uintptr_t x : np.meshes) if (x == m) return;
        np.meshes.push_back(m);
        if (!np.mesh) { np.mesh = m; np.meshCls = mcls; }
    };
    for (const auto& e : np.comps)
    {
        if (e.second.find("SkeletalMesh") != std::string::npos
         || e.second.find("SkinnedMesh") != std::string::npos)
            addMesh(e.first, e.second);
        if (IsCompCls(e.second) && (e.second.rfind("Hit", 0) == 0 || e.second.find("Hit") != std::string::npos || e.second.find("Box") != std::string::npos))
            np.hits.push_back(e);
    }
    // 2b) ACharacter::Mesh direto (0x798) caso nao esteja na lista de componentes
    {
        uintptr_t m798 = 0;
        if (RB(np.actor + Off::Mesh, &m798, 8) && HeapPtr(m798))
        {
            const std::string cn = ClassOfCached(m798);
            if (cn.find("SkeletalMesh") != std::string::npos || cn.find("SkinnedMesh") != std::string::npos)
                addMesh(m798, cn);
        }
    }
    // 3) child actor chain: o mesh esqueletico real fica no child actor.
    for (const auto& e : np.comps)
    {
        if (e.second.find("ChildActor") == std::string::npos) continue;
        int childOff = -1, meshOff = -1;
        std::string childCls, mcn;
        const uintptr_t mesh = MeshViaChild(e.first, mcn, childOff, meshOff, childCls);
        if (mesh) addMesh(mesh, mcn);
    }
    // 4) fallback direto: actor+0x7A0 = ChildActorComponent
    {
        uintptr_t cac = 0;
        if (RB(np.actor + 0x7A0, &cac, 8) && HeapPtr(cac))
        {
            int childOff = -1, meshOff = -1;
            std::string childCls, mcn;
            const uintptr_t mesh = MeshViaChild(cac, mcn, childOff, meshOff, childCls);
            if (mesh)
            {
                addMesh(mesh, mcn);
                if (np.meshes.size() == 1)
                    L("child-actor mesh: child+0x%X mesh+0x%X mesh=0x%llX cls=%s\n",
                      childOff, meshOff, (unsigned long long)mesh, mcn.c_str());
            }
        }
    }
}

static const ActorParts* PartsFor(uintptr_t actor)
{
    if (!actor) return nullptr;
    for (const auto& p : g_parts) if (p.actor == actor) return &p;
    // capacidade fixa: os ponteiros devolvidos acima continuam validos
    if (g_parts.capacity() < 512) g_parts.reserve(512);
    if (g_parts.size() >= 512) return nullptr;
    ActorParts np; np.actor = actor;
    BuildParts(np);
    g_parts.push_back(std::move(np));
    for (const auto& p : g_parts) if (p.actor == actor) return &p;
    return nullptr;
}

// Poda caches enderecados por ACTOR que sairam da entity list. Chamada pelo
// RefreshLinks a cada varredura. Sem a poda: (a) pawn destruido/morreu ficava com
// mesh/classe antiga quando o UE recicla o endereco para outro objeto; (b) com o
// tempo o cache lotava (512) e Players que ENTRAM na partida depois nao ganhavavam
// mesh/bones — o bug do joiner.
static void PruneEntityCaches(const std::vector<ActorLink>& links)
{
    auto vivo = [&](uintptr_t actor) {
        for (const auto& l : links) if (l.actor == actor) return true;
        return false;
    };

    if (!g_parts.empty())
    {
        const size_t antes = g_parts.size();
        g_parts.erase(std::remove_if(g_parts.begin(), g_parts.end(),
            [&](const ActorParts& p) { return !vivo(p.actor); }), g_parts.end());
        if (g_parts.size() != antes)
            L("poda: %d parts removidos da entity (%zu -> %zu)\n",
              (int)(antes - g_parts.size()), antes, g_parts.size());
    }

    // heroCache: todos os keys sao atores
    g_off.heroCache.erase(std::remove_if(g_off.heroCache.begin(), g_off.heroCache.end(),
        [&](const auto& e) { return !vivo(e.key); }), g_off.heroCache.end());

    // g_clsCache mistura atores e componentes: remove so as chaves que eram
    // atores da varredura ANTERIOR e sairam (endereco reciclado = classe errada)
    static std::vector<uintptr_t> s_prevActors;
    if (!s_prevActors.empty())
    {
        auto eraAtore = [&](uintptr_t k) {
            for (auto a : s_prevActors) if (a == k) return true;
            return false;
        };
        g_clsCache.erase(std::remove_if(g_clsCache.begin(), g_clsCache.end(),
            [&](const std::pair<uintptr_t, std::string>& e) {
                return !vivo(e.first) && eraAtore(e.first);
            }), g_clsCache.end());
    }
    s_prevActors.clear();
    s_prevActors.reserve(links.size());
    for (const auto& l : links) s_prevActors.push_back(l.actor);
}

// loga uma vez a lista medida, para os offsets ficarem auditaveis
static void LogParts(const ActorParts& np)
{
    static std::vector<uintptr_t> logados;
    for (auto a : logados) if (a == np.actor) return;
    if (logados.size() > 24) logados.clear();
    logados.push_back(np.actor);
    std::string s;
    for (const auto& e : np.comps)
    {
        if (s.size() + e.second.size() > 1100) { s += "..."; break; }
        s += "|"; s += e.second; s += " ";
    }
    L("componentes: actor 0x%llX lista=0x%X qtd=%d mesh=%s hitboxes=%d %s\n",
      (unsigned long long)np.actor, (unsigned)np.listOff, (int)np.comps.size(),
      np.meshCls.empty() ? "NAO" : np.meshCls.c_str(), (int)np.hits.size(), s.c_str());
}

// Testa se o bloco em d e um array de FTransforms de um corpo: quaternio
// unitario em (quase) todos os ossos e extensao 3D do tamanho de um corpo.
// A extensao e pela diagonal da caixa (nao so Z): nao depende do eixo "para
// cima" que o jogo usa. Retorna a extensao (0 = nao e um array de ossos).
static int TryTransformBlob(uintptr_t d, int n, int& strideOut, int& trOffOut)
{
    for (int s : { 0x30, 0x50, 0x60 })
    {
        const int unit = (s == 0x30) ? 4 : 8;
        if ((size_t)n * s > 0x60000) continue;
        std::vector<unsigned char> all((size_t)n * s);
        if (!RB(d, all.data(), (DWORD)all.size())) continue;
        double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30, z0 = 1e30, z1 = -1e30;
        int unit_ok = 0;
        for (int k = 0; k < n; ++k)
        {
            const unsigned char* p = all.data() + (size_t)k * s;
            if (QuatUnit(p, unit)) ++unit_ok;
            const double x = ReadScalar(p + 4 * unit, unit);
            const double y = ReadScalar(p + 5 * unit, unit);
            const double z = ReadScalar(p + 6 * unit, unit);
            if (!(x > -1e6 && x < 1e6 && y > -1e6 && y < 1e6 && z > -1e6 && z < 1e6)) break;
            if (x < x0) x0 = x; if (x > x1) x1 = x;
            if (y < y0) y0 = y; if (y > y1) y1 = y;
            if (z < z0) z0 = z; if (z > z1) z1 = z;
            if (k == n - 1)
            {
                if (unit_ok * 10 < n * 9) break;
                const double ext = std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0) + (z1 - z0) * (z1 - z0));
                if (ext < 40.0 || ext > 1500.0) break;
                strideOut = s; trOffOut = 4 * unit;
                return (int)ext;
            }
        }
    }
    return 0;
}

// mesh -> ComponentSpaceTransforms: valida a forma do TArray e a geometria de
// TODOS os ossos. Entre candidatos que passam, o do espaco do componente e o de
// maior extensao (abbraca o corpo inteiro; o de espaco local e relativo ao pai).
static bool HuntTransforms(uintptr_t mesh, int& off, int& stride, int& trOff, int& num)
{
    // 0x100..0x1100: o CST do SDK vive em 0xE78, FORA do 0x900 antigo — o caco
    // "nenhum array de ossos" era so o range nao chegar la. RB_upto porque o
    // mesh e pequeno e um chunk ilegivel nao pode zerar a busca inteira.
    const int lo = 0x100, span = 0x1000;
    std::vector<unsigned char> blk((size_t)span, 0);
    const DWORD got = RB_upto(mesh + lo, blk.data(), (DWORD)span);
    if (got < 0x18)
    {
        L("transforms: bloco do mesh ilegivel (mesh=0x%llX)\n", (unsigned long long)mesh);
        return false;
    }
    int bestSpread = -1, formas = 0, arraysInternos = 0;
    for (int o = 0; o + 0x18 <= (int)got; o += 8)
    {
        uintptr_t d = 0; int32_t n = 0, mx = 0;
        memcpy(&d, blk.data() + o, 8);
        memcpy(&n, blk.data() + o + 8, 4);
        memcpy(&mx, blk.data() + o + 12, 4);
        if (!HeapPtr(d) || mx < n || mx > 65536) continue;

        // (a) TArray<FTransform> direto
        if (n >= 10 && n <= 400)
        {
            ++formas;
            int st = 0, tr = 0;
            const int sp = TryTransformBlob(d, n, st, tr);
            if (sp > bestSpread)
            {
                bestSpread = sp;
                off = lo + o; stride = st; trOff = tr; num = n;
                L("transforms: mesh+0x%X data=0x%llX num=%d stride=0x%X extensao=%d\n",
                  off, (unsigned long long)d, n, st, sp);
            }
        }
        // (b) TArray<TArray<FTransform>> (UE5: ComponentSpaceTransformsArray)
        else if (n >= 1 && n <= 8)
        {
            ++arraysInternos;
            for (int el : { 0x10, 0x18, 0x20, 0x28, 0x30 })
            {
                for (int k = 0; k < n; ++k)
                {
                    unsigned char in[0x18] = {};
                    if (!RB(d + (size_t)k * el, in, sizeof(in))) continue;
                    uintptr_t d2 = 0; int32_t n2 = 0, mx2 = 0;
                    memcpy(&d2, in, 8); memcpy(&n2, in + 8, 4); memcpy(&mx2, in + 12, 4);
                    if (!HeapPtr(d2) || n2 < 10 || n2 > 400 || mx2 < n2 || mx2 > 65536) continue;
                    int st = 0, tr = 0;
                    const int sp = TryTransformBlob(d2, n2, st, tr);
                    if (sp > bestSpread)
                    {
                        bestSpread = sp;
                        off = lo + o; stride = st; trOff = tr; num = n2;
                        L("transforms: mesh+0x%X -> array interno (elem 0x%X, %d) data=0x%llX num=%d stride=0x%X extensao=%d\n",
                          off, el, k, (unsigned long long)d2, n2, st, sp);
                    }
                }
            }
        }
    }
    if (bestSpread <= 0)
        L("transforms: %d arrays de ossos + %d arrays de arrays no mesh, nenhum com quaternios unitarios + extensao de corpo\n",
          formas, arraysInternos);
    return bestSpread > 0;
}

static uintptr_t FindSkeletonObj(uintptr_t mesh)
{
    unsigned char blk[0x400] = {};
    const int lo = 0x200;
    if (!RB(mesh + lo, blk, sizeof(blk))) return 0;
    int tent = 0;
    for (int o = 0; o + 8 <= (int)sizeof(blk); o += 8)
    {
        uintptr_t p = 0; memcpy(&p, blk + o, 8);
        if (!HeapPtr(p)) continue;
        if (++tent > 50) break;
        const std::string cn = ClassName(p);
        if (cn.find("Skeleton") != std::string::npos)
        {
            L("skeleton: mesh+0x%X -> '%s'\n", lo + o, cn.c_str());
            return p;
        }
    }
    return 0;
}

// mesh -> USkeleton com validacao de classe em cada nivel. O offset compilado
// (SkeletalMeshAsset 0xCE0 / Skeleton 0x108) e a semente; se nao bater, caça o
// asset pela classe "SkeletalMesh" e o skeleton pelo "Skeleton". Sem esta rede,
// um patch nessa cadeia nao derruba os ossos — so a hierarquia, e o ESP voltaria
// a desenhar linha nenhuma.
static uintptr_t SkeletonViaAsset(uintptr_t mesh)
{
    auto skOf = [&](uintptr_t asset) -> uintptr_t
    {
        if (!HeapPtr(asset)) return 0;
        uintptr_t sk = 0;
        if (mrv::comm::try_read<uintptr_t>(asset + Off::SkeletalMeshSkeleton, sk) && PtrOk(sk) &&
            ClsHas(sk, { "Skeleton" })) return sk;
        int so = -1; uintptr_t sk2 = 0;
        if (ScanClass(asset, 0x60, 0x300, { "Skeleton" }, sk2, so))
        {
            L("skeleton: Skeleton MOVIDO asset+0x%X (0x%llX)\n", so, (unsigned long long)sk2);
            return sk2;
        }
        return 0;
    };
    uintptr_t skMesh = 0, sk = 0;
    if (mrv::comm::try_read<uintptr_t>(mesh + Off::SkeletalMeshAsset, skMesh) && PtrOk(skMesh))
        sk = skOf(skMesh);
    if (!sk)
    {
        uintptr_t asset = 0; int ao = -1;
        if (ScanClass(mesh, 0x800, 0xE00, { "SkeletalMesh", "SkinnedMesh" }, asset, ao))
        {
            L("skeleton: SkeletalMeshAsset MOVIDO mesh+0x%X -> 0x%llX (0x%llX no antigo)\n",
              ao, (unsigned long long)asset, (unsigned long long)skMesh);
            sk = skOf(asset);
        }
    }
    if (!sk) sk = FindSkeletonObj(mesh);
    return sk;
}

// BoneTree: TArray<FBoneNode> {FName, int32 pai}. O campo do pai e achado
// testando a invariant real: pai < filho sempre e raiz == -1.
struct TreeCache
{
    uintptr_t sk = 0;
    int count = 0;
    bool failed = false;   // ja tentou e nao achou: nao re-tenta a cada frame
    std::vector<int32_t> parents;
    std::vector<std::string> names;
    std::vector<uint8_t> coreBone;
    int headIdx = -1;
    int chestIdx = -1;
    int hipIdx = -1;
};
static std::vector<TreeCache> g_trees;

static std::string ToLowerStr(const std::string& s)
{
    std::string out = s;
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return out;
}

static bool IsIgnoredBoneName(const std::string& lo)
{
    if (lo.find("weapon") != std::string::npos || lo.find("gun") != std::string::npos) return true;
    if (lo.find("cape") != std::string::npos || lo.find("cloth") != std::string::npos) return true;
    if (lo.find("hair") != std::string::npos) return true;
    if (lo.find("tail") != std::string::npos || lo.find("wing") != std::string::npos) return true;
    if (lo.find("prop") != std::string::npos) return true;
    if (lo.find("hat") != std::string::npos) return true;
    if (lo.rfind("ik_", 0) == 0) return true;
    if (lo.find("_ik") != std::string::npos) return true;
    return false;
}

static bool IsCoreSkeletonBoneName(const std::string& lo)
{
    if (lo.empty() || lo == "root" || lo == "origin") return false;
    if (IsIgnoredBoneName(lo)) return false;
    bool isCore = false;
    if (lo.find("pelvis") != std::string::npos || lo.find("hip") != std::string::npos) isCore = true;
    if (lo.find("spine") != std::string::npos || lo.find("chest") != std::string::npos) isCore = true;
    if (lo.find("neck") != std::string::npos || lo.find("head") != std::string::npos) isCore = true;
    if (lo.find("clavicle") != std::string::npos || lo.find("shoulder") != std::string::npos) isCore = true;
    if (lo.find("upperarm") != std::string::npos || lo.find("forearm") != std::string::npos ||
        lo.find("lowerarm") != std::string::npos || lo.find("hand") != std::string::npos ||
        lo.find("arm") != std::string::npos) isCore = true;
    if (lo.find("thigh") != std::string::npos || lo.find("upleg") != std::string::npos ||
        lo.find("calf") != std::string::npos || lo.find("shin") != std::string::npos ||
        lo.find("leg") != std::string::npos || lo.find("foot") != std::string::npos ||
        lo.find("ankle") != std::string::npos) isCore = true;
    if (lo.find("finger") != std::string::npos || lo.find("toe") != std::string::npos) isCore = false;
    return isCore;
}

static void ResolveSemanticBones(TreeCache& t)
{
    t.headIdx = -1; t.chestIdx = -1; t.hipIdx = -1;
    t.coreBone.assign(t.names.size(), 0);
    int headScore = 99, chestScore = 99, hipScore = 99;
    for (int i = 0; i < (int)t.names.size(); ++i)
    {
        if (t.names[i].empty()) continue;
        const std::string lo = ToLowerStr(t.names[i]);
        if (IsCoreSkeletonBoneName(lo)) t.coreBone[i] = 1;
        if (IsIgnoredBoneName(lo)) continue;

        if (lo == "head" || lo == "bip001-head" || lo == "head_jnt") {
            if (headScore > 0) { t.headIdx = i; headScore = 0; }
        } else if (headScore > 1 && lo.find("neck") != std::string::npos &&
                    lo.find("head") != std::string::npos && lo.find("end") == std::string::npos && lo.find("top") == std::string::npos) {
            t.headIdx = i; headScore = 1;
        }

        if (lo == "spine_03" || lo == "spine3" || lo == "chest" || lo == "upperchest") {
            if (chestScore > 0) { t.chestIdx = i; chestScore = 0; }
        } else if (chestScore > 1 && (lo == "spine_02" || lo == "spine2" || lo.find("chest") != std::string::npos)) {
            t.chestIdx = i; chestScore = 1;
        } else if (chestScore > 2 && lo.find("spine") != std::string::npos && lo.find("pelvis") == std::string::npos) {
            t.chestIdx = i; chestScore = 2;
        }

        if (lo == "pelvis" || lo == "hips" || lo == "hip") {
            if (hipScore > 0) { t.hipIdx = i; hipScore = 0; }
        } else if (hipScore > 1 && (lo == "spine_01" || lo == "spine1")) {
            t.hipIdx = i; hipScore = 1;
        }
    }
}

static const TreeCache* TreeFor(uintptr_t sk)
{
    for (const auto& t : g_trees) if (t.sk == sk) return &t;
    return nullptr;
}

static bool LoadTree(uintptr_t sk, int boneCount)
{
    if (const TreeCache* e = TreeFor(sk)) return !e->failed;
    if (g_trees.size() > 128) g_trees.clear();

    // leitura do cabecalho TArray em skeleton+off
    auto arrAt = [](uintptr_t o, uintptr_t& data, int32_t& num, int32_t& mx) -> bool {
        unsigned char h[0x18] = {};
        data = 0; num = 0; mx = 0;
        if (!RB(o, h, sizeof(h))) return false;
        memcpy(&data, h, 8); memcpy(&num, h + 8, 4); memcpy(&mx, h + 12, 4);
        return HeapPtr(data) && num > 0 && mx >= num;
    };

    // pega (stride,nome,pai) que sobrevive; -1 quando nenhum
    auto tryCand = [&](uintptr_t data, int n, int node, int nameOff, int parOff) -> bool
    {
        if (parOff + 4 > node || nameOff + 8 > node) return false;
        std::vector<unsigned char> all((size_t)n * node);
        if (!RB(data, all.data(), (DWORD)all.size())) return false;
        std::vector<int32_t> par(n, -2);
        for (int i = 0; i < n; ++i)
        {
            int32_t pv = 0;
            memcpy(&pv, all.data() + (size_t)i * node + parOff, 4);
            if (pv >= i || pv < -1) return false;
            par[i] = pv;
        }
        if (par[0] != -1) return false;            // raiz nao tem pai
        std::vector<std::string> names(n);
        int legiveis = 0;
        for (int i = 0; i < n; ++i)
        {
            uint32_t w[2] = {};
            memcpy(w, all.data() + (size_t)i * node + nameOff, 8);
            if (w[0] && w[0] < 0x800000u)
            {
                names[i] = GetName((int32_t)w[0]);
                if (!names[i].empty() && names[i] != "None") ++legiveis;
            }
        }
        if (legiveis * 2 < n) return false;         // metade sem nome = layout errado
        TreeCache t;
        t.sk = sk; t.count = n; t.parents = std::move(par); t.names = std::move(names);
        ResolveSemanticBones(t);
        g_trees.push_back(std::move(t));
        return true;
    };

    // 1) o layout MEDIDO nesta build (probe_reflect --sem): o array em
    // skeleton+0x70 tem 574 nos de 0x10 com FName em +0x00 e int32 pai em +0x0C,
    // cadeia Root(-1) -> pelvis(0) -> spine_01(1) valida nos 64 primeiros nos.
    {
        uintptr_t data = 0; int32_t n = 0, mx = 0;
        if (arrAt(sk + (int)Off::SkeletonBoneTree, data, n, mx) &&
            n >= boneCount - 4 && n <= 2048 &&
            tryCand(data, n, 0x10, 0x00, 0x0C))
        {
            const TreeCache& t = g_trees.back();
            L("bonetree: skeleton+0x%X node=0x10 nome=+0x00 pai=+0x0C ossos=%d raiz='%s' meio='%s' (layout medido)\n",
              (unsigned)Off::SkeletonBoneTree, t.count,
              t.count > 0 ? t.names[0].c_str() : "?",
              (size_t)t.count > (size_t)boneCount / 2 ? t.names[boneCount / 2].c_str() : "?");
            return true;
        }
    }

    // 2) lastro: varre os TArrays do skeleton e todos os grafados plausiveis
    unsigned char blk[0x400] = {};
    const int lo = 0x20;
    if (RB(sk + lo, blk, sizeof(blk)))
    {
        for (int o = 0; o + 0x18 <= (int)sizeof(blk); o += 8)
        {
            uintptr_t d = 0; int32_t n = 0, mx = 0;
            memcpy(&d, blk + o, 8);
            memcpy(&n, blk + o + 8, 4);
            memcpy(&mx, blk + o + 12, 4);
            // BoneNodes e SEMPRE maior que o numero de transforms do componente
            // (o esqueleto guarda ossos extras); a janela antiga +/-96 e o teto de
            // 512 descartavam os herois reais (574 nos, 352 transforms).
            if (!HeapPtr(d) || n < boneCount - 4 || n > 2048 || mx < n) continue;
            // na ordem do mais provavel (o grafado medido) para o mais exotico
            for (int node : { 0x10, 0x8, 0x18, 0x20 })
                for (int parOff : { 0xC, 4, 8 })
                    for (int nameOff : { 0, 4, 8 })
                        if (tryCand(d, n, node, nameOff, parOff))
                        {
                            const TreeCache& t = g_trees.back();
                            L("bonetree: skeleton+0x%X node=0x%X nome=+0x%X pai=+0x%X ossos=%d raiz='%s'\n",
                              lo + o, node, nameOff, parOff, t.count,
                              t.count > 0 ? t.names[0].c_str() : "?");
                            return true;
                        }
        }
    }
    L("bonetree: nao resolvido em skeleton 0x%llX (boneCount=%d)\n",
      (unsigned long long)sk, boneCount);
    {
        TreeCache t; t.sk = sk; t.failed = true;   // cache negativo: loga 1x
        g_trees.push_back(std::move(t));
    }
    return false;
}

// ComponentToWorld do componente: quaternio + traducao. A build pode guardar
// FTransform em double (LWC) ou float, entao os dois formatos sao testados. A
// origem tem que cair perto da raiz do actor — so assim o osso e confiavel.
static bool FindC2W(uintptr_t comp, const Vec3& ref, int& outOff, int& outUnit)
{
    const int cands[] = { (int)Off::ComponentToWorld, 0x1A0, 0x1B0, 0x1C0, 0x1D0, 0x1E0, 0x200, 0x210, 0x220 };
    for (int c : cands)
    {
        unsigned char t[0x70] = {};
        if (!RB(comp + c, t, sizeof(t))) continue;
        for (int unit : { 8, 4 })
        {
            double q[4] = {};
            for (int k = 0; k < 4; ++k) q[k] = ReadScalar(t + k * unit, unit);
            const double nq = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
            if (!(nq > 0.5 && nq < 2.0)) continue;
            Vec3 mp{ ReadScalar(t + 4 * unit, unit), ReadScalar(t + 5 * unit, unit), ReadScalar(t + 6 * unit, unit) };
            const double dd = (mp.x - ref.x) * (mp.x - ref.x) + (mp.y - ref.y) * (mp.y - ref.y)
                            + (mp.z - ref.z) * (mp.z - ref.z);
            if (dd < 400.0 * 400.0)
            {
                outOff = c; outUnit = unit;
                L("ossos: ComponentToWorld em comp+0x%X (%s, %.0f uu da raiz)\n",
                  c, unit == 8 ? "double" : "float", std::sqrt(dd));
                return true;
            }
        }
    }
    return false;
}

// hitboxes REAIS do jogo (classes "Hit*") viram o esqueleto quando o mesh
// esqueletico nao esta exposto no actor: cada ponto e a posicao medida de um
// componente de colisao de parte do corpo, nunca uma proporcao inventada.
static int HitRank(const std::string& n)
{
    static const char* keys[] = {
        "Head", "Neck", "Chest", "Abdomen", "Waist", "Pelvis", "Hips",
        "Thigh", "UpLeg", "Calf", "LowerLeg", "Ankle", "Foot", nullptr
    };
    for (int i = 0; keys[i]; ++i) if (n.find(keys[i]) != std::string::npos) return i;
    static const char* arm[] = { "Shoulder", "Clavicle", "UpperArm", "Forearm", "Hand", nullptr };
    for (int i = 0; arm[i]; ++i) if (n.find(arm[i]) != std::string::npos) return 2 + i;
    return -1;
}

static bool g_hitLogged = false;

static bool ReadHitBones(uintptr_t actor, std::vector<Vec3>& world, std::vector<int32_t>& parents)
{
    world.clear(); parents.clear();
    const ActorParts* pt = PartsFor(actor);
    if (!pt || pt->hits.size() < 3) return false;
    uintptr_t root = 0;
    Vec3 rp{};
    const bool temRef = mrv::comm::try_read<uintptr_t>(actor + Off::RootComponent, root)
                     && PtrOk(root) && RootWorldPos(root, rp);
    struct P { Vec3 v; int rank; std::string name; };
    std::vector<P> pts;
    for (const auto& hs : pt->hits)
    {
        Vec3 w{};
        if (!RootWorldPos(hs.first, w)) continue;
        if (temRef)
        {
            const double dx = w.x - rp.x, dy = w.y - rp.y, dz = w.z - rp.z;
            if (dx * dx + dy * dy + dz * dz > 300.0 * 300.0) continue;
        }
        const int rk = HitRank(hs.second);
        if (rk < 0) continue;
        pts.push_back({ w, rk, hs.second });
    }
    if (pts.size() < 3) return false;
    std::sort(pts.begin(), pts.end(), [](const P& a, const P& b) { return a.rank < b.rank; });
    double zmin = 1e30, zmax = -1e30;
    for (const auto& p : pts) { if (p.v.z < zmin) zmin = p.v.z; if (p.v.z > zmax) zmax = p.v.z; }
    const double altura = std::fabs(zmax - zmin);
    if (altura < 20.0 || altura > 400.0)
    {
        L("hitboxes: %d partes mas a altura medida e %.0f uu — nao e um corpo\n", (int)pts.size(), altura);
        return false;
    }
    int ultimo = -1;
    for (size_t i = 0; i < pts.size(); ++i)
    {
        world.push_back(pts[i].v);
        parents.push_back(ultimo);
        if (i == 0 || pts[i].rank != pts[i - 1].rank) ultimo = (int)i;
    }
    if (!g_hitLogged)
    {
        g_hitLogged = true;
        std::string nomes;
        for (const auto& p : pts) { nomes += p.name; nomes += " "; }
        L("hitboxes: %d partes medidas (altura %.0f uu): %s\n", (int)pts.size(), altura, nomes.c_str());
    }
    return true;
}

static bool ResolveBones(uintptr_t actor)
{
    if (g_off.bonesTried && g_off.bonesMode != 0) return true;
    if (g_off.bonesTried && g_off.bonesMode == 0) { g_off.bonesTried = false; g_off.bonesFails = 0; }
    const ActorParts* pt = PartsFor(actor);
    if (!pt) { ++g_off.bonesFails; return false; }
    LogParts(*pt);
    g_off.compListOff = pt->listOff;

    // 1) CST hardcoded do SDK: mesh+0x0E78 = TArray<FTransform> LWC stride 0x60
    if (pt->mesh)
    {
        g_off.meshCls = pt->meshCls;
        unsigned char hdr[0x18] = {};
        if (RB(pt->mesh + Off::CachedComponentSpaceTransforms, hdr, sizeof(hdr)))
        {
            uintptr_t data = 0; int32_t cnt = 0, mx = 0;
            memcpy(&data, hdr, 8); memcpy(&cnt, hdr + 8, 4); memcpy(&mx, hdr + 12, 4);
            if (HeapPtr(data) && cnt >= 8 && cnt <= 800 && mx >= cnt && mx <= 800)
            {
                g_off.meshCst = (int)Off::CachedComponentSpaceTransforms;
                g_off.cstStride = (int)Off::CSTStrideLWC;
                g_off.cstTrOff = (int)Off::CSTTranslationOffset;
                g_off.boneCount = cnt;
                g_off.meshC2W = (int)Off::ComponentToWorld;
                g_off.c2WUnit = 8;
                // Skeleton: mesh+0xCE0 -> SkeletalMesh+0x108 -> Skeleton+0x70 BoneTree
                const uintptr_t sk = SkeletonViaAsset(pt->mesh);
                g_off.skPtr = sk;
                if (sk) { g_off.meshSk = 1; LoadTree(sk, cnt); }
                g_off.bonesMode = 1;
                g_off.bonesTried = true;
                L("ossos: RESOLVIDOS hardcoded (mesh '%s' 0x%llX) cst=+0x%X stride=+0x%X ossos=%d sk=%s\n",
                  pt->meshCls.c_str(), (unsigned long long)pt->mesh, g_off.meshCst,
                  g_off.cstStride, g_off.boneCount, sk ? "ok" : "NAO");
                return true;
            }
            L("ossos: CST+0xE78 invalido data=0x%llX n=%d max=%d\n",
              (unsigned long long)data, cnt, mx);
        }
        else L("ossos: CST+0xE78 ilegivel no mesh 0x%llX\n", (unsigned long long)pt->mesh);

        // 1b) o offset do CST nao vale mais neste build: caça o array medindo a
        //     GEOMETRIA (quaternion unitario em quase todos os ossos + extensao
        //     de um corpo inteiro). Mesma validacao do caminho 1, entao nao
        //     aceita lixo — e descobre o stride real (float x LWC) so lendo.
        int hoff = 0, hst = 0, htr = 0, hnum = 0;
        if (HuntTransforms(pt->mesh, hoff, hst, htr, hnum))
        {
            g_off.meshCls = pt->meshCls;
            g_off.meshCst = hoff;
            g_off.cstStride = hst;
            g_off.cstTrOff = htr;
            g_off.boneCount = hnum;
            g_off.meshC2W = (int)Off::ComponentToWorld;
            g_off.c2WUnit = 8;
            const uintptr_t sk = SkeletonViaAsset(pt->mesh);
            g_off.skPtr = sk;
            if (sk) { g_off.meshSk = 1; LoadTree(sk, hnum); }
            g_off.bonesMode = 1;
            g_off.bonesTried = true;
            L("ossos: RESOLVIDOS por varredura (mesh '%s' 0x%llX) cst=+0x%X stride=+0x%X tr=+0x%X ossos=%d sk=%s\n",
              pt->meshCls.c_str(), (unsigned long long)pt->mesh, g_off.meshCst,
              g_off.cstStride, g_off.cstTrOff, g_off.boneCount, sk ? "ok" : "NAO");
            return true;
        }
    }

    // 2) caminho das hitboxes do jogo (posicoes medidas, partes nomeadas)
    if (pt->hits.size() >= 3)
    {
        std::vector<Vec3> w; std::vector<int32_t> par;
        if (ReadHitBones(actor, w, par))
        {
            g_off.bonesMode = 2;
            g_off.bonesTried = true;
            g_off.boneCount = (int)w.size();
            L("ossos: RESOLVIDOS (hitboxes reais do jogo) %d partes\n", (int)w.size());
            return true;
        }
    }
    ++g_off.bonesFails;
    L("ossos: sem caminho no actor 0x%llX (mesh=%s hitboxes=%d comps=%d) — tentativa %d\n",
      (unsigned long long)actor, pt->meshCls.empty() ? "NAO" : pt->meshCls.c_str(),
      (int)pt->hits.size(), (int)pt->comps.size(), g_off.bonesFails);
    return false;
}

// ossos de um actor em mundo: ComponentSpaceTransforms rotacionados/postos
// pelo ComponentToWorld do proprio mesh. Cada mesh tem sua propria contagem —
// nao exige igual a global. Se 0xE78 vazio, tenta 0xE68 (BoneSpaceTransforms).
static uintptr_t SkeletonOf(uintptr_t mesh);
static bool ReadActorBones(uintptr_t mesh, std::vector<Vec3>& world, const std::vector<int32_t>*& parents)
{
    parents = nullptr;
    const int s = g_off.cstStride;
    if (s <= 0 || !HeapPtr(mesh)) return false;
    // Usa estritamente CachedComponentSpaceTransforms (0xE78); NAO usar 0xE68
    // (BoneSpaceTransforms e espaco local ao osso-pai e colapsa tudo nos pes).
    uintptr_t d = 0; int32_t cnt = 0;
    unsigned char hdr[0x18] = {};
    if (RB(mesh + g_off.meshCst, hdr, sizeof(hdr))) {
        memcpy(&d, hdr, 8); memcpy(&cnt, hdr + 8, 4);
    }
    if (!HeapPtr(d) || cnt < 5 || cnt > 800) return false;
    const int n = cnt < 512 ? cnt : 512;
    std::vector<unsigned char> tr((size_t)n * s);
    if (!RB(d, tr.data(), (DWORD)tr.size())) return false;
    unsigned char c2w[0x70] = {};
    if (!RB(mesh + g_off.meshC2W, c2w, sizeof(c2w))) return false;
    const int cu = g_off.c2WUnit;
    double q[4] = {};
    for (int k = 0; k < 4; ++k) q[k] = ReadScalar(c2w + k * cu, cu);
    const double nn = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
    if (!(nn > 0.5 && nn < 2.0)) return false;
    const Vec3 base{ ReadScalar(c2w + 4 * cu, cu), ReadScalar(c2w + 5 * cu, cu), ReadScalar(c2w + 6 * cu, cu) };
    const int unit = (s == 0x30) ? 4 : 8;
    world.resize(n);
    for (int i = 0; i < n; ++i)
    {
        const unsigned char* p = tr.data() + (size_t)i * s + g_off.cstTrOff;
        Vec3 local{};
        if (unit == 8) memcpy(&local, p, 24);  // translation at offset 32, 3 doubles
        else
        {
            float f[3] = {};
            memcpy(f, p, 12);
            local.x = f[0]; local.y = f[1]; local.z = f[2];
        }
        // Rotate the local translation by the C2W quaternion
        const double qx = q[0], qy = q[1], qz = q[2], qw = q[3];
        const double cx = 2.0 * (qy * local.z - qz * local.y);
        const double cy = 2.0 * (qz * local.x - qx * local.z);
        const double cz = 2.0 * (qx * local.y - qy * local.x);
        Vec3 r;
        r.x = local.x + qw * cx + (qy * cz - qz * cy);
        r.y = local.y + qw * cy + (qz * cx - qx * cz);
        r.z = local.z + qw * cz + (qx * cy - qy * cx);
        world[i] = { base.x + r.x, base.y + r.y, base.z + r.z + 50.0 };
    }
    // A arvore tem que ser do skeleton DESTE mesh: o grafo global (g_off.skPtr) e
    // do primeiro corpo que resolveu e os indices nao batem com os ossos lidos
    // aqui (malha de 31 ossos com arvore de 1714 = esqueleto ligado a esmo).
    const uintptr_t skM = SkeletonOf(mesh);
    if (skM)
    {
        if (!TreeFor(skM)) LoadTree(skM, n);
        const TreeCache* t = TreeFor(skM);
        if (t && (int)t->parents.size() >= n) parents = &t->parents;
    }
    return true;
}

// ---------------------------------------------------------------------------
// VIDA — caminho ASC hardcoded do SDK:
//   character+0x1BB8 -> ASC -> +0x3DC8 SpawnedAttributes TArray
//   set[0]+0x4C = Health.CurrentValue, set[0]+0x5C = MaxHealth.CurrentValue
// ---------------------------------------------------------------------------
static bool PlausibleAttr(double c, double b)
{
    return c == c && b == b && b >= 50.0 && b <= 10000.0 && c >= 0.0 && c <= b * 1.15;
}

// ---------------------------------------------------------------------------
// --ascdiag: coleta o ground truth da build viva. Onde esta o ASC, onde esta o
// TArray de AttributeSets dentro dele, e que pares (Base, Current) plausiveis
// cada set contem. Loga tudo; nao decide nada — o resolver e escrito depois,
// em cima dos numeros medidos aqui.
// ---------------------------------------------------------------------------
static void DiagAttrSet(uintptr_t set, const std::string& cls)
{
    constexpr int span = 0x800;
    std::vector<unsigned char> blk(span, 0);
    const int have = (int)RB_upto(set, blk.data(), span);
    if (have < 0x80)
    {
        L("diag:   set 0x%llX ilegivel (%d bytes) '%s'\n",
          (unsigned long long)set, have, cls.c_str());
        return;
    }
    L("diag:   set=0x%llX '%s'\n", (unsigned long long)set, cls.c_str());
    int shown = 0;
    for (int o = 0; o + 8 <= have && shown < 10; o += 4)
    {
        float a = 0, b = 0;
        memcpy(&a, blk.data() + o, 4);
        memcpy(&b, blk.data() + o + 4, 4);
        if (a < 50.f || a > 10000.f || b != b || b < 0.f || b > a * 1.15f) continue;
        float a2 = 0.f, b2 = 0.f;
        if (o + 0x18 <= span)
        {
            memcpy(&a2, blk.data() + o + 0x10, 4);
            memcpy(&b2, blk.data() + o + 0x14, 4);
        }
        L("diag:     +0x%03X base=%.1f cur=%.1f   vizinho +0x%03X base=%.1f cur=%.1f\n",
          o, a, b, o + 0x10, a2, b2);
        ++shown;
    }
}

static void DiagAscScan(uintptr_t asc, const char* tag)
{
    constexpr int span = 0x6000;
    std::vector<unsigned char> blk(span, 0);
    const int have = (int)RB_upto(asc, blk.data(), span);
    if (have < 0x100)
    {
        L("diag: %s ASC 0x%llX ilegivel (%d bytes)\n", tag, (unsigned long long)asc, have);
        return;
    }
    int found = 0;
    for (int o = 0; o + 0x18 <= have; o += 8)
    {
        uintptr_t d = 0; int32_t n = 0, mx = 0;
        memcpy(&d, blk.data() + o, 8);
        memcpy(&n, blk.data() + o + 8, 4);
        memcpy(&mx, blk.data() + o + 12, 4);
        if (n < 1 || n > 16 || mx < n || mx > 512 || !PtrOk(d)) continue;
        std::vector<uintptr_t> els((size_t)n, 0);
        if (!RB(d, els.data(), (DWORD)(n * 8))) continue;
        int ok = 0;
        std::string first;
        for (int i = 0; i < n; ++i)
        {
            if (!PtrOk(els[i])) continue;
            const std::string cn = ClassOfCached(els[i]);
            if (cn.find("AttributeSet") == std::string::npos) continue;
            ++ok;
            if (first.empty()) first = cn;
        }
        if (!ok) continue;
        ++found;
        L("diag: %s TArray de sets em asc+0x%X (hardcoded = +0x%X) n=%d max=%d attributeSets=%d primeiro='%s'\n",
          tag, o, (unsigned)Off::SpawnedAttributes, n, mx, ok, first.c_str());
        for (int i = 0; i < n; ++i)
            if (PtrOk(els[i])) DiagAttrSet(els[i], ClassOfCached(els[i]));
    }
    if (!found) L("diag: %s ASC 0x%llX: nenhum TArray de AttributeSet em 0x0..0x%X\n",
                  tag, (unsigned long long)asc, span);
}

static void DiagActor(uintptr_t actor)
{
    if (!actor) return;
    bool porClasse = false;
    for (const auto& pr : g_parts)
    {
        if (pr.actor != actor) continue;
        for (const auto& c : pr.comps)
        {
            if (c.second.find("AbilitySystem") == std::string::npos) continue;
            porClasse = true;
            uintptr_t member = 0;
            mrv::comm::try_read<uintptr_t>(actor + Off::AbilitySystemComponent, member);
            L("diag: actor=0x%llX comps=+0x%X ASC pela classe=0x%llX '%s' | actor+0x%X=0x%llX %s\n",
              (unsigned long long)actor, (unsigned)pr.listOff, (unsigned long long)c.first,
              c.second.c_str(), (unsigned)Off::AbilitySystemComponent,
              (unsigned long long)member, member == c.first ? "bate" : "NAO BATE");
            DiagAscScan(c.first, "classe");
        }
        break;
    }
    uintptr_t asc = 0;
    if (mrv::comm::try_read<uintptr_t>(actor + Off::AbilitySystemComponent, asc) && PtrOk(asc))
        DiagAscScan(asc, "hardcoded");
    else if (!porClasse)
        L("diag: actor=0x%llX sem ASC (nem pela classe nem em actor+0x%X)\n",
          (unsigned long long)actor, (unsigned)Off::AbilitySystemComponent);
}

// Primitive: le a vida pela cadeia ASC -> TArray<UAttributeSet*> -> set.
// Todos os offsets vem de g_off (resolvidos no vivo), nunca de constante.
static bool ReadHpChain(uintptr_t actor, int ascOff, int saOff, int curOff, int maxOff,
                        double& cur, double& mx)
{
    if (!HeapPtr(actor) || ascOff < 0 || saOff < 0 || curOff < 0 || maxOff < 0) return false;
    uintptr_t asc = 0;
    if (!mrv::comm::try_read<uintptr_t>(actor + (uintptr_t)ascOff, asc) || !HeapPtr(asc))
        return false;
    const uintptr_t sa = asc + (uintptr_t)saOff;
    uintptr_t saData = 0; int32_t saN = 0, saMx = 0;
    if (!mrv::comm::try_read<uintptr_t>(sa, saData) || !HeapPtr(saData)) return false;
    mrv::comm::try_read<int32_t>(sa + 8, saN);
    mrv::comm::try_read<int32_t>(sa + 12, saMx);
    if (saN <= 0 || saN > 16 || saMx < saN) return false;
    for (int i = 0; i < saN; ++i)
    {
        uintptr_t set = 0;
        if (!mrv::comm::try_read<uintptr_t>(saData + (uintptr_t)i * 8, set) || !HeapPtr(set))
            continue;
        float fc = 0, fm = 0;
        if (!mrv::comm::try_read<float>(set + (uintptr_t)curOff, fc)) continue;
        if (!mrv::comm::try_read<float>(set + (uintptr_t)maxOff, fm)) continue;
        if (!PlausibleAttr(fc, fm)) continue;
        cur = fc; mx = fm; return true;
    }
    return false;
}

static bool ReadHpAsc(uintptr_t actor, double& cur, double& mx)
{
    if (!g_off.hpOk) return false;   // sem cadeia adotada: nao paga leitura no ciclo
    return ReadHpChain(actor, g_off.ascOff, g_off.spawnedAttrOff, g_off.hpCur, g_off.hpMax, cur, mx);
}

// Onde o actor guarda o ponteiro do ASC. Patch move esse offset; o que nao muda
// e o ASC aparecer como componente do actor com a classe "...AbilitySystem...".
static int FindPtrOffset(uintptr_t base, uintptr_t want, int span)
{
    std::vector<unsigned char> blk((size_t)span, 0);
    const int have = (int)RB_upto(base, blk.data(), (DWORD)span);
    for (int o = 0; o + 8 <= have; o += 8)
    {
        uintptr_t v = 0;
        memcpy(&v, blk.data() + o, 8);
        if (v == want) return o;
    }
    return -1;
}

// TArray<UAttributeSet*> dentro do ASC: pela FORMA {ptr,num,max} + a CLASSE dos
// elementos. Medido no vivo: o patch moveu o array de +0x3DC8 para +0x3E80 sem
// mexer em nada dentro do set — entao a ancora tem que ser a classe.
// Retorna TODOS os candidatos (ordenados): o primeiro pode ser outro TArray com
// elementos de classe parecida, e a cadeia só vale depois de medir vida nele.
static bool FindAttrArrays(uintptr_t asc, std::vector<int>& offsOut)
{
    constexpr int span = 0x6000;
    std::vector<unsigned char> blk(span, 0);
    const int have = (int)RB_upto(asc, blk.data(), span);
    for (int o = 0; o + 0x18 <= have && (int)offsOut.size() < 6; o += 8)
    {
        uintptr_t d = 0; int32_t n = 0, mx = 0;
        memcpy(&d, blk.data() + o, 8);
        memcpy(&n, blk.data() + o + 8, 4);
        memcpy(&mx, blk.data() + o + 12, 4);
        if (n < 1 || n > 16 || mx < n || mx > 512 || !HeapPtr(d)) continue;
        std::vector<uintptr_t> els((size_t)n, 0);
        if (!RB(d, els.data(), (DWORD)(n * 8))) continue;
        int ok = 0;
        for (int i = 0; i < n; ++i)
        {
            if (!HeapPtr(els[i])) continue;
            if (ClassOfCached(els[i]).find("AttributeSet") == std::string::npos) continue;
            ++ok;
        }
        if (!ok) continue;
        offsOut.push_back(o);
    }
    return !offsOut.empty();
}

// A dupla de FGameplayAttributeData que e Health seguido de MaxHealth: stride
// 0x10 com 8 bytes de pad entre eles (medido: Health +0x48/+0x4C, Max +0x58/+0x5C).
// Tier 1 exige o pad zerado. Tier 2 (fallback) exige que os dois CurrentValue
// estejam NAO-zerados: um par deslocado 4 bytes cai em pad e le 0.
static bool FindHealthPair(uintptr_t set, int& curOut, int& maxOut, int& tierOut)
{
    constexpr int span = 0x800;
    std::vector<unsigned char> blk(span, 0);
    const int have = (int)RB_upto(set, blk.data(), span);
    auto zeros = [&](int o) -> bool {
        return o >= 0 && o + 8 <= have &&
               blk[(size_t)o] == 0 && blk[(size_t)o + 1] == 0 && blk[(size_t)o + 2] == 0 && blk[(size_t)o + 3] == 0 &&
               blk[(size_t)o + 4] == 0 && blk[(size_t)o + 5] == 0 && blk[(size_t)o + 6] == 0 && blk[(size_t)o + 7] == 0;
    };
    int fbCur = -1, fbMax = -1;
    for (int o = 0; o + 0x18 <= have; o += 4)
    {
        float hb = 0, hc = 0, mb = 0, mc = 0;
        memcpy(&hb, blk.data() + o, 4);
        memcpy(&hc, blk.data() + o + 4, 4);
        memcpy(&mb, blk.data() + o + 0x10, 4);
        memcpy(&mc, blk.data() + o + 0x14, 4);
        if (!PlausibleAttr(hc, hb) || !PlausibleAttr(mc, mb)) continue;
        if (mb < hb) continue;          // MaxHealth tem que cobrir Health
        if (zeros(o + 8))
        {
            curOut = o + 4;
            maxOut = o + 0x10;
            tierOut = 1;
            return true;
        }
        if (fbCur < 0 && hc > 0.f && mc > 0.f) { fbCur = o + 4; fbMax = o + 0x10; }
    }
    if (fbCur >= 0)
    {
        curOut = fbCur;
        maxOut = fbMax;
        tierOut = 2;
        return true;
    }
    return false;
}

// Resolve a cadeia completa num actor e grava em g_off. So retorna true depois
// de medir vida de verdade com os offsets novos. Cada etapa loga por que falhou:
// sem isso a re-derivacao e muda e nao se descobre o elo quebrado no vivo.
// Reflexao primeiro: a UClass do boneco diz onde esta o ASC, a do ASC diz onde
// esta SpawnedAttributes, e a do set diz onde estao Health/MaxHealth (com o
// offset interno do FGameplayAttributeData). Nada disso depende de numero
// compilado — se o patch mover, a leitura ja vem do valor novo.
static bool ResolveHpChainRefl(uintptr_t actor, const char* why)
{
    int aOff = -1, saOff = -1;
    if (!ReflFind(actor, "AbilitySystemComponent", aOff) || aOff < 0) return false;
    uintptr_t asc = 0;
    if (!mrv::comm::try_read<uintptr_t>(actor + (uintptr_t)aOff, asc) || !HeapPtr(asc)) return false;
    if (!ReflFind(asc, "SpawnedAttributes", saOff) || saOff < 0) return false;
    uintptr_t d = 0; int32_t n = 0;
    if (!mrv::comm::try_read<uintptr_t>(asc + (uintptr_t)saOff, d) || !HeapPtr(d)) return false;
    mrv::comm::try_read<int32_t>(asc + (uintptr_t)saOff + 8, n);
    if (n <= 0 || n > 16) return false;
    for (int32_t i = 0; i < n; ++i)
    {
        uintptr_t set = 0;
        if (!mrv::comm::try_read<uintptr_t>(d + (uintptr_t)i * 8, set) || !HeapPtr(set)) continue;
        int curOff = -1, maxOff = -1;
        if (!ReflFindInStruct(set, "Health", "CurrentValue", curOff)) continue;
        if (!ReflFindInStruct(set, "MaxHealth", "BaseValue", maxOff)) continue;
        double c = 0, m = 0;
        if (!ReadHpChain(actor, aOff, saOff, curOff, maxOff, c, m))
        {
            if (why) L("vida: %s reflexao set 0x%llX '%s' com par +0x%X/+0x%X nao le plausivel\n",
                       why, (unsigned long long)set, ClassOfCached(set).c_str(), curOff, maxOff);
            continue;
        }
        g_off.ascOff = aOff;
        g_off.spawnedAttrOff = saOff;
        g_off.hpCur = curOff;
        g_off.hpMax = maxOff;
        g_off.hpTier = 1;
        g_off.hpDbl = false;
        L("vida: cadeia por REFLEXAO actor+0x%X -> asc+0x%X -> Health.Current=+0x%X MaxHealth.Base=+0x%X (%.0f/%.0f) '%s'\n",
          aOff, saOff, curOff, maxOff, c, m, ClassOfCached(set).c_str());
        return true;
    }
    return false;
}

static bool ResolveHpChain(uintptr_t actor, const char* why)
{
    if (ResolveHpChainRefl(actor, why)) return true;
    std::vector<uintptr_t> ascs;
    uintptr_t byOff = 0;
    if (g_off.ascOff >= 0 &&
        mrv::comm::try_read<uintptr_t>(actor + (uintptr_t)g_off.ascOff, byOff) && HeapPtr(byOff))
        ascs.push_back(byOff);
    for (const auto& pr : g_parts)
    {
        if (pr.actor != actor) continue;
        for (const auto& c : pr.comps)
            if (c.second.find("AbilitySystem") != std::string::npos && HeapPtr(c.first))
                ascs.push_back(c.first);
        break;
    }
    if (ascs.empty())
    {
        if (why) L("vida: %s actor=0x%llX sem ASC (offset +0x%X e componentes)\n",
                   why, (unsigned long long)actor, g_off.ascOff);
        return false;
    }
    for (uintptr_t asc : ascs)
    {
        const int aOff = FindPtrOffset(actor, asc, 0x2000);
        if (aOff < 0)
        {
            if (why) L("vida: %s ASC 0x%llX nao aparece dentro do actor em 0x2000 bytes\n",
                       why, (unsigned long long)asc);
            continue;
        }
        std::vector<int> saCands;
        if (!FindAttrArrays(asc, saCands))
        {
            if (why) L("vida: %s ASC 0x%llX: nenhum TArray de AttributeSet em 0x6000\n",
                       why, (unsigned long long)asc);
            continue;
        }
        for (int saOff : saCands)
        {
            uintptr_t d = 0; int32_t n = 0;
            if (!mrv::comm::try_read<uintptr_t>(asc + (uintptr_t)saOff, d) || !HeapPtr(d)) continue;
            mrv::comm::try_read<int32_t>(asc + (uintptr_t)saOff + 8, n);
            if (n <= 0 || n > 16) continue;
            for (int32_t i = 0; i < n; ++i)
            {
                uintptr_t set = 0;
                if (!mrv::comm::try_read<uintptr_t>(d + (uintptr_t)i * 8, set) || !HeapPtr(set)) continue;
                int curOff = 0, maxOff = 0, tier = 0;
                if (!FindHealthPair(set, curOff, maxOff, tier))
                {
                    if (why) L("vida: %s set 0x%llX '%s': sem par Health/MaxHealth (tier 1 e 2)\n",
                               why, (unsigned long long)set, ClassOfCached(set).c_str());
                    continue;
                }
                double c = 0, m = 0;
                if (!ReadHpChain(actor, aOff, saOff, curOff, maxOff, c, m)) continue;
                g_off.ascOff = aOff;
                g_off.spawnedAttrOff = saOff;
                g_off.hpCur = curOff;
                g_off.hpMax = maxOff;
                g_off.hpTier = tier;
                g_off.hpDbl = false;
                L("vida: cadeia resolvida no vivo actor+0x%X -> asc+0x%X -> set health=+0x%X max=+0x%X (tier %d) (%.0f/%.0f)\n",
                  aOff, saOff, curOff, maxOff, tier, c, m);
                return true;
            }
        }
    }
    return false;
}

// A cadeia adotada e do BUILD do jogo, nao da partida: vai para o mesmo cache do
// auto-update (chave = fingerprint do exe), entao patch novo = re-deriva, mesmo
// build = comeca ja com os offsets certos e so revalida.
static void HpCacheSave()
{
    mrv::au::put_members(g_off.ascOff, g_off.spawnedAttrOff, g_off.hpCur, g_off.hpMax);
}

static void HpCacheSeed()
{
    if (g_off.hpOk) return;
    int asc = -1, sets = -1, cur = -1, mx = -1;
    if (!mrv::au::get_members(asc, sets, cur, mx)) return;
    g_off.ascOff = asc;
    g_off.spawnedAttrOff = sets;
    g_off.hpCur = cur;
    g_off.hpMax = mx;
    g_off.hpTier = 1;
    g_off.hpDbl = false;
    L("vida: cadeia do cache asc=+0x%X sets=+0x%X health=+0x%X max=+0x%X (validando no vivo)\n",
      asc, sets, cur, mx);
}

static void HealthValidate(const std::vector<Player>& players)
{
    if (g_off.hpOk) return;
    if (g_off.hpTries >= 40)
    {
        // A fase rapida acabou: em vez de perder a partida inteira, re-arma um
        // scan lento (um actor a cada 20 s) ate conseguir.
        static ULONGLONG s_re = 0;
        const ULONGLONG now = GetTickCount64();
        if (now - s_re < 20000) return;
        s_re = now;
        g_off.hpTries = 34;
    }
    ++g_off.hpTries;

    int total = 0;
    for (const auto& pl : players) if (pl.actor) ++total;
    // Derivar a cadeia pode acontecer ate no lobby (um actor basta); adotar
    // exige partida com mundo real, senao o ESP jura que viu dano onde nao ha.
    if (total < 1) return;

    // Sem leitura com os offsets atuais, re-deriva a cadeia antes de medir.
    {
        double c0 = 0, m0 = 0;
        bool fura = false;
        for (const auto& pl : players)
            if (pl.actor && ReadHpChain(pl.actor, g_off.ascOff, g_off.spawnedAttrOff,
                                        g_off.hpCur, g_off.hpMax, c0, m0)) { fura = true; break; }
        if (!fura)
        {
            // UM actor por tentativa: o scan le o ASC inteiro e 17 de uma vez
            // travaria o overlay por segundos.
            static size_t s_rr = 0;
            std::vector<uintptr_t> acts;
            for (const auto& pl : players) if (pl.actor) acts.push_back(pl.actor);
            if (!acts.empty())
            {
                if (s_rr >= acts.size()) s_rr = 0;
                const bool fala = (g_off.hpTries % 8) == 0;
                const uintptr_t alvo = acts[s_rr++];
                if (!ResolveHpChain(alvo, fala ? "scan" : nullptr) && fala)
                    L("vida: re-derivacao falhou no actor 0x%llX (tentativa %d)\n",
                      (unsigned long long)alvo, g_off.hpTries);
            }
        }
    }

    int good = 0, moved = 0, deadZero = 0;
    for (const auto& pl : players)
    {
        if (!pl.actor) continue;
        double cur = 0, mx = 0;
        if (!ReadHpChain(pl.actor, g_off.ascOff, g_off.spawnedAttrOff,
                         g_off.hpCur, g_off.hpMax, cur, mx)) continue;
        ++good;
        if (cur < mx * 0.995) ++moved;
        if (!pl.alive && cur < 1.0) ++deadZero;
    }
    // tier 1 (pad zerado) e evidencia suficiente com o mundo cheio; tier 2 so
    // entra se houver sinal de dano/morte, senao um par deslocado passaria.
    if (total >= 3 && good >= total / 2 &&
        (moved >= 1 || deadZero >= 1 || (g_off.hpTier == 1 && good >= 4)))
    {
        g_off.hpOk = true;
        g_off.hpTried = true;
        g_off.hpCls = "ASC";
        L("vida: ADOTADO health=+0x%X max=+0x%X (%d/%d ok, %d dano, %d morto) asc=+0x%X sets=+0x%X tier=%d\n",
          g_off.hpCur, g_off.hpMax, good, total, moved, deadZero,
          g_off.ascOff, g_off.spawnedAttrOff, g_off.hpTier);
        // tier 1 = pad zerado (estrutural); tier 2 so adota com sinal de dano,
        // que e prova funcional da cadeia. Ambos valem gravar no cache.
        HpCacheSave();
    }
    else if (g_off.hpTries % 10 == 0)
    {
        L("vida: ainda sem leitura (%d/%d ok, %d dano, %d morto) tentativa %d\n",
          good, total, moved, deadZero, g_off.hpTries);
    }
}

// nome real do heroi: a CLASSE decodificada do actor (nada de id chutado)
static std::string HeroNameOf(uintptr_t actor)
{
    if (!actor) return "";
    for (const auto& e : g_off.heroCache) if (e.key == actor) return e.name;
    std::string cn = ClassName(actor);
    if (cn.size() > 2 && cn.compare(cn.size() - 2, 2, "_C") == 0) cn = cn.substr(0, cn.size() - 2);
    // classes reais sao "1057_CharacterBP" — o sufixo nao agrega no display
    if (cn.size() > 12 && cn.compare(cn.size() - 12, 12, "_CharacterBP") == 0)
        cn = cn.substr(0, cn.size() - 12);
    if (g_off.heroCache.size() > 250) g_off.heroCache.clear();
    g_off.heroCache.push_back({ actor, cn });
    return cn;
}

// acha o mesh esqueletico direto do actor
// ordem: lista de componentes (0x5B8) primeiro, depois mesh direto, depois child-actor
static uintptr_t FindMeshDirect(uintptr_t actor)
{
    if (!HeapPtr(actor)) return 0;
    uintptr_t mesh = 0;
    // caminho 1: lista de componentes (0x5B8) — procura MarvelSkeletalMeshComponent
    uintptr_t compArr = 0; int32_t compN = 0;
    if (mrv::comm::try_read<uintptr_t>(actor + 0x5B8, compArr) && HeapPtr(compArr))
    {
        mrv::comm::try_read<int32_t>(actor + 0x5B8 + 8, compN);
        if (compN > 0 && compN < 64)
        {
            for (int i = 0; i < compN; ++i)
            {
                uintptr_t comp = 0;
                if (mrv::comm::try_read<uintptr_t>(compArr + (uintptr_t)i * 8, comp) && HeapPtr(comp))
                {
                    const std::string cn = ClassName(comp);
                    if (cn.find("SkeletalMesh") != std::string::npos || cn.find("SkinnedMesh") != std::string::npos)
                        return comp;
                }
            }
        }
    }
    // caminho 2: actor+0x798 direto (Mesh em ACharacter)
    if (mrv::comm::try_read<uintptr_t>(actor + 0x798, mesh) && HeapPtr(mesh))
    {
        const std::string cn = ClassName(mesh);
        if (cn.find("SkeletalMesh") != std::string::npos || cn.find("SkinnedMesh") != std::string::npos)
            return mesh;
    }
    // caminho 3: actor+0x7A0 -> ChildActorComponent -> +0x340 -> ChildActor -> +0x708 -> Mesh
    uintptr_t cac = 0, child = 0;
    if (mrv::comm::try_read<uintptr_t>(actor + 0x7A0, cac) && HeapPtr(cac) &&
        mrv::comm::try_read<uintptr_t>(cac + 0x340, child) && HeapPtr(child) &&
        mrv::comm::try_read<uintptr_t>(child + 0x708, mesh) && HeapPtr(mesh))
    {
        return mesh;
    }
    return 0;
}

// mesh -> USkeleton: cada heroi tem o proprio esqueleto, e a arvore (BoneTree)
// so e carregada uma vez por ponteiro. Sem este cache, a arvore do PRIMEIRO heroi
// resolvido nao servia pros demais e ficava "bonetree: nao resolvido".
static std::vector<std::pair<uintptr_t, uintptr_t>> g_meshSk;
static uintptr_t SkeletonOf(uintptr_t mesh)
{
    for (const auto& e : g_meshSk) if (e.first == mesh) return e.second;
    const uintptr_t sk = SkeletonViaAsset(mesh);
    if (g_meshSk.size() > 64) g_meshSk.clear();
    g_meshSk.push_back({ mesh, sk });
    return sk;
}

// ---- cache de ossos por ACTOR -----------------------------------------------
// O CachedComponentSpaceTransforms so e atualizado enquanto o boneco ESTA SENDO
// renderizado: uma leitura falha num unico frame derrubava os ossos e a caixa
// voltava pro fallback root+height — era o ESP piscando (medido ao vivo: ossos
// 4 -> 11 -> 10 -> 6 ciclos seguidos com os mesmos 17 jogadores). Guarda a
// ultima leitura boa e reusa por BONE_KEEP_MS, sem renovar o tempo na reuso
// (boneco fora de tela fica velho e volta pro fallback, que e mais honesto).
struct BoneEnt { std::vector<Vec3> bones; std::vector<int32_t> par; int headBone = -1; int chestBone = -1; int hipBone = -1; ULONGLONG t; };
static std::vector<std::pair<uintptr_t, BoneEnt>> g_boneCache;
static constexpr ULONGLONG BONE_KEEP_MS = 1200;

// Cache de leitura cara por ACTOR (pos/vida/nome usados no score de links).
// O score antigo chamava RootWorldPos + ReadHpAsc (4-10 idas ao driver) para
// CADA link de CADA jogador a cada 30 Hz — era o pico de 30-37 ms da etapa
// 'jogadores'. TTL curto mantem vivo o que importa sem re-pagar o driver.
struct LinkProbe { Vec3 pos{}; bool posOk = false; double hp = -1, hpMax = 0; bool hpOk = false; bool temHero = false; ULONGLONG t = 0; };
static std::unordered_map<uintptr_t, LinkProbe> g_linkProbe;
// le pos+vida+nome do actor UMA vez e guarda 500 ms (score de links + HP final)
static void ProbeLinkRoot(uintptr_t actor, uintptr_t root)
{
    if (!actor) return;
    const ULONGLONG now = GetTickCount64();
    auto it = g_linkProbe.find(actor);
    if (it != g_linkProbe.end() && now - it->second.t < 500) return;
    LinkProbe np;
    np.t = now;
    if (root)
    {
        unsigned char pb[0x40] = {};
        if (mrv::comm::read_buf(root + g_off.rootPos - 0x20, pb, sizeof(pb)))
        {
            Vec3 v{}; memcpy(&v, pb + 0x20, 24);
            if (SanePos(v)) { np.pos = v; np.posOk = true; }
        }
    }
    if (g_off.hpOk)
    {
        double c = 0, m = 0;
        if (ReadHpAsc(actor, c, m)) { np.hp = c; np.hpMax = m; np.hpOk = true; }
    }
    np.temHero = !HeroNameOf(actor).empty();
    if (it == g_linkProbe.end())
    {
        if (g_linkProbe.size() > 512) g_linkProbe.clear();
        g_linkProbe.emplace(actor, np);
    }
    else it->second = np;
}
static const LinkProbe* ProbeOf(uintptr_t actor)
{
    if (!actor) return nullptr;
    auto it = g_linkProbe.find(actor);
    if (it == g_linkProbe.end()) return nullptr;
    if (GetTickCount64() - it->second.t >= 500) return nullptr;
    return &it->second;
}

static void AttachBones(Player& p)
{
    if (!p.actor || g_off.bonesMode == 0) return;
    uintptr_t mesh = 0;
    const ActorParts* pt = PartsFor(p.actor);
    if (pt && pt->mesh) mesh = pt->mesh;
    if (!mesh) mesh = FindMeshDirect(p.actor);

    const ULONGLONG now = GetTickCount64();
    BoneEnt* hit = nullptr;
    for (auto& e : g_boneCache)
        if (e.first == p.actor) { hit = &e.second; break; }

    std::vector<Vec3> world;
    std::vector<int32_t> hitPar;
    const std::vector<int32_t>* par = nullptr;
    bool okRead = false;
    if (mesh) okRead = ReadActorBones(mesh, world, par) && world.size() >= 2;
    if (!okRead && pt && pt->meshes.size() > 1)
    {
        for (uintptr_t altMesh : pt->meshes)
        {
            if (altMesh == mesh) continue;
            world.clear();
            par = nullptr;
            if (ReadActorBones(altMesh, world, par) && world.size() >= 2)
            {
                mesh = altMesh;
                okRead = true;
                break;
            }
        }
    }
    if (!okRead && ReadHitBones(p.actor, world, hitPar) && world.size() >= 2)
    {
        par = &hitPar;
        okRead = true;
    }
    if (okRead)
    {
        // guarda de sanidade: o esqueleto tem que nascer perto da raiz DO
        // BONECO. Mesh de clone/prop (que fica no 0,0 ou em outro actor) passa
        // em toda a validacao geometrica do transform e desenhava osso
        // flutuando longe da caixa.
        double sx = 0, sy = 0, sz = 0;
        for (const auto& b : world) { sx += b.x; sy += b.y; sz += b.z; }
        const double n = (double)world.size();
        const double dx = sx / n - p.pos.x, dy = sy / n - p.pos.y, dz = sz / n - p.pos.z;
        const double dRaiz = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dRaiz > 600.0)
        {
            static bool s_longeLog = false;
            if (!s_longeLog)
            {
                s_longeLog = true;
                L("ossos: descartados — centro a %.0f uu da raiz (mesh 0x%llX '%s')\n",
                  dRaiz, (unsigned long long)mesh, g_off.meshCls.c_str());
            }
            world.clear();
        }
    }
    if (!world.empty())
    {
        p.bones.swap(world);
        if (par) p.bonePar = *par;
        const uintptr_t sk = mesh ? SkeletonOf(mesh) : 0;
        if (sk && !TreeFor(sk)) LoadTree(sk, (int)p.bones.size());
        const TreeCache* t = sk ? TreeFor(sk) : nullptr;
        if (!par && t && (int)t->parents.size() >= (int)p.bones.size()) p.bonePar = t->parents;
        if (t && !t->failed)
        {
            if (t->coreBone.size() >= p.bones.size())
                p.boneCore.assign(t->coreBone.begin(), t->coreBone.begin() + p.bones.size());
            if (t->headIdx >= 0 && t->headIdx < (int)p.bones.size()) p.headBone = t->headIdx;
            if (t->chestIdx >= 0 && t->chestIdx < (int)p.bones.size()) p.chestBone = t->chestIdx;
            if (t->hipIdx >= 0 && t->hipIdx < (int)p.bones.size()) p.hipBone = t->hipIdx;
        }
        // paralelo 1:1 com p.bones: o desenho so usa a hierarquia quando os dois
        // tem o mesmo tamanho; pai apontando para fora do conjunto ja e ignorado.
        if (p.bonePar.size() > p.bones.size()) p.bonePar.resize(p.bones.size());
        // pai vindo da arvore (574 nos) pode apontar para indice maior que o
        // numero de transforms lidos (352) — zera para nao ligar osso fantasma
        for (auto& pa : p.bonePar)
            if (pa < 0 || pa >= (int32_t)p.bones.size()) pa = -1;
        if (hit) { hit->bones = p.bones; hit->par = p.bonePar; hit->headBone = p.headBone; hit->chestBone = p.chestBone; hit->hipBone = p.hipBone; hit->t = now; }
        else
        {
            if (g_boneCache.size() > 96) g_boneCache.erase(g_boneCache.begin());
            g_boneCache.push_back({ p.actor, { p.bones, p.bonePar, p.headBone, p.chestBone, p.hipBone, now } });
        }
        return;
    }
    // leitura falhou (mesh culado / cache vazio): reusa a ultima boa se recente
    if (hit && !hit->bones.empty() && now - hit->t <= BONE_KEEP_MS)
    {
        p.bones = hit->bones;
        p.bonePar = hit->par;
        p.headBone = hit->headBone;
        p.chestBone = hit->chestBone;
        p.hipBone = hit->hipBone;
    }
}

static void ReadCycle()
{
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    QueryPerformanceFrequency(&freq);

    Snapshot s;
    s.reads = mrv::comm::stat_reads.load();
    s.fails = mrv::comm::stat_read_fail.load();
    static char stage[96];
    stage[0] = 0;
    // declarados antes dos saltos de saida (goto nao pode pular inicializacao)
    std::vector<uintptr_t> psList;
    Blocks blocks;
    int chosenOff = -1;

    uintptr_t world = 0;
    if (!mrv::comm::try_read<uintptr_t>(mrv::comm::base_address + Off::GWorld, world) || !PtrOk(world))
    {
        snprintf(stage, sizeof stage, "GWorld invalid (0x%llX)", (unsigned long long)world);
        goto done_empty;
    }

    // troca de mundo (fim de partida -> menu -> partida nova): TUDO que e ponteiro
    // de objeto morre, os offsets de classe continuam validos.
    // IMPORTANTE: no menu o GWorld FICA PULANDO entre dois ponteiros (media 20+
    // pulos por segundo). Cada pulo limpa os links e re-varre tudo, e era isso que
    // derrubava o ESP na troca de partida. So aceita mundo novo depois de 500ms
    // parado; enquanto instavel segura no ultimo mundo que deu jogadores.
    {
        static uintptr_t prevWorld = 0;
        static uintptr_t candWorld = 0;
        static DWORD candTick = 0;
        if (world != prevWorld)
        {
            // Primeira leitura (prevWorld==0): aceita direto. O check de estabilidade
            // de 500ms so existe para filtrar o flap do MENU; numa injecao mid-match
            // o mundo ja e estavel e nao faz sentido esperar.
            if (prevWorld == 0)
            {
                L("mundo inicial 0x%llX aceito direto (injecao mid-match OK)\n",
                  (unsigned long long)world);
                prevWorld = world;
                candWorld = world;
                candTick = GetTickCount();
            }
            else
            {
                if (world != candWorld) { candWorld = world; candTick = GetTickCount(); }
                if (GetTickCount() - candTick >= 500)
                {
                    L("mundo trocado 0x%llX -> 0x%llX (estavel): re-resolvendo\n",
                      (unsigned long long)prevWorld, (unsigned long long)world);
                    prevWorld = world;
                    g_links.clear();
                    g_linksTick = 0;
                    g_off.psPawn = -1;
                    g_off.psPawnTried = false;
                    g_off.pawnRoot = -1;
                    s_rootHint = 0;
                    g_off.bonesTried = false;
                    g_off.bonesFails = 0;
                    g_off.bonesMode = 0;
                    g_off.compListOff = -1;
                    g_off.meshCls.clear();
                    g_off.meshCst = -1;
                    g_off.boneCount = 0;
                    g_off.skPtr = 0;
                    g_parts.clear();
                    g_clsCache.clear();
                    g_hitLogged = false;
                    g_off.hpTried = false;
                    g_off.hpCls.clear();
                    // a cadeia e por build, nao por partida: quem ja foi adotada
                    // fica; so o estado falho reabre as tentativas.
                    if (!g_off.hpOk) g_off.hpTries = 0;
                    g_trees.clear();
                    g_meshSk.clear();
                    g_off.heroCache.clear();
                }
                else if (g_goodWorld && PtrOk(g_goodWorld))
                {
                    world = g_goodWorld;
                }
                else
                {
                    snprintf(stage, sizeof stage, "unstable world (0x%llX)", (unsigned long long)world);
                    goto done_empty;
                }
            }
        }
        else if (candWorld != prevWorld)
        {
            // cancela a candidatura quando o mundo VOLTA ao anterior: sem isso, o
            // flap do menu (w0,w1,w0,w1...) reiniciava o candTick a cada alternada
            // e o novo mundo acabava aceito sem nunca ficar 500ms parado — o que
            // gerava clears repetidos de links/offsets e piscava o ESP no menu.
            candWorld = prevWorld;
        }
    }

    {
        // ---- cadeia local ----
        uintptr_t gi = 0, lpArr = 0, lp = 0, pc = 0, pcm = 0, pawn = 0;
        int32_t lpCnt = 0;
        mrv::comm::try_read<uintptr_t>(world + Off::OwningGameInstance, gi);
        if (PtrOk(gi))
        {
            mrv::comm::try_read<uintptr_t>(gi + Off::LocalPlayers, lpArr);
            mrv::comm::try_read<int32_t>(gi + Off::LocalPlayers + 8, lpCnt);
            if (PtrOk(lpArr) && lpCnt > 0) mrv::comm::try_read<uintptr_t>(lpArr, lp);
        }
        if (PtrOk(lp)) mrv::comm::try_read<uintptr_t>(lp + Off::PlayerController, pc);
        if (!PtrOk(pc))
        {
            snprintf(stage, sizeof stage, "no PlayerController (gi=0x%llX lp=0x%llX lpCnt=%d)",
                     (unsigned long long)gi, (unsigned long long)lp, lpCnt);
            goto done_empty;
        }

        mrv::comm::try_read<uintptr_t>(pc + g_off.pcm, pcm);
        mrv::comm::try_read<uintptr_t>(pc + g_off.ackPawn, pawn);

        // log debug: mostra o PCM lido
        static DWORD s_pcmLog = 0;
        if (GetTickCount() - s_pcmLog > 5000) {
            s_pcmLog = GetTickCount();
            L("debug: pc=0x%llX pcmOff=0x%X pcm=0x%llX pawn=0x%llX\n",
              (unsigned long long)pc, g_off.pcm, (unsigned long long)pcm, (unsigned long long)pawn);
        }

        // guarda PC global para o aimbot (ControlRotation write)
        g_off.pc = pc;

        // ---- camera ----
        if (PtrOk(pcm))
        {
            s.pcm = pcm;
            const uintptr_t cc = pcm + g_off.cameraCache;   // base do FCameraCacheEntry
            const uintptr_t pov = cc + Off::POV;
            // le da BASE do cache (nem so do POV): sem os 0x10 bytes que vem antes
            // nao da para saber onde a Location comeca — era essa a peca que faltava.
            unsigned char camBuf[0x80] = {};
            if (mrv::comm::read_buf(cc, camBuf, sizeof(camBuf)))
            {
                const int pv = Off::POV;                     // POV dentro do buffer
                float locA[3] = {};
                memcpy(locA, camBuf + pv + Off::POVLocation, 12);
                const double magA = std::abs((double)locA[0]) + std::abs((double)locA[1]) +
                                    std::abs((double)locA[2]);

                // O bloco e float, nao double (o dump de 03/11 provou: FOV vem
                // 00 00 A0 42 = 80.0f, e como double viria 00 00 00 00 00 00 54 40).
                // Dois candidatos disputam o mesmo slot de rotacao e usam o MESMO
                // FOV (0x30 do POV = 80.0):
                //   A = POV comeca em 0x10 (como o offsets.hpp diz) -> rot em 0x28;
                //   B = POV comeca em 0x04 (Timestamp de 4B, nao 0x10) -> rot em 0x10.
                float fovD = 0.f;
                memcpy(&fovD, camBuf + pv + Off::POVFOV, 4);
                float rotF[3] = {};
                memcpy(rotF, camBuf + pv + Off::POVRotation, 12);
                float locB[3] = {}, rotB[3] = {};
                const int pvB = pv - 0x0C;                   // 0x10 - 0x0C = 4 (>=0)
                if (pvB >= 0)
                {
                    memcpy(locB, camBuf + pvB, 12);
                    memcpy(rotB, camBuf + pv, 12);
                }
                const double magB = (pvB >= 0)
                    ? std::abs((double)locB[0]) + std::abs((double)locB[1]) + std::abs((double)locB[2])
                    : 0.0;
                auto rotOk = [](double p, double y, double r) {
                    return std::isfinite(p) && std::isfinite(y) && std::isfinite(r) &&
                           std::abs(p) <= 90.0 && std::abs(y) <= 360.0 && std::abs(r) <= 180.0;
                };
                // C = o layout original (double/FVector3d): so passa quando a base
                // esta certa — em 0x1D00 ele lia lixo, em 0x7A0 ele le a camera.
                Vec3 locC{}, rotC{};
                memcpy(&locC, camBuf + pv + Off::POVLocation, 24);
                memcpy(&rotC, camBuf + pv + Off::POVRotation, 24);
                const double magC = std::abs(locC.x) + std::abs(locC.y) + std::abs(locC.z);

                double distA = 1e18, distB = 1e18, distC = 1e18;
                auto evalFit = [&](double lx, double ly, double lz, double rx, double ry, double rz,
                                   float FOV, double m, double& dist) -> bool {
                    dist = 1e18;
                    if (!(FOV > 50.f && FOV < 170.f)) return false;
                    if (!rotOk(rx, ry, rz)) return false;
                    if (!(m > 0.05 && m < 5e6)) return false;
                    if (g_camRefOk)
                    {
                        dist = std::abs(lx - g_camRef.x) + std::abs(ly - g_camRef.y) +
                               std::abs(lz - g_camRef.z);
                        if (dist > 3000.0) return false;   // camera fica perto do pawn
                    }
                    else if (m <= 10.0) return false;      // sem pawn: exige coord de mapa
                    return true;
                };
                const bool fitA = evalFit(locA[0], locA[1], locA[2], rotF[0], rotF[1], rotF[2],
                                          fovD, magA, distA);
                const bool fitB = pvB >= 0 &&
                                  evalFit(locB[0], locB[1], locB[2], rotB[0], rotB[1], rotB[2],
                                          fovD, magB, distB);
                const bool fitC = evalFit(locC.x, locC.y, locC.z, rotC.x, rotC.y, rotC.z,
                                          fovD, magC, distC);

                int want = 0;
                double best = 1e18;
                auto keep = [&](int id, bool ok, double d) {
                    if (ok && (want == 0 || d < best)) { want = id; best = d; }
                };
                keep(1, fitA, distA);
                keep(2, fitB, distB);
                keep(3, fitC, distC);

                // histerese: so troca (ou perde) o layout apos 3 leituras seguidas —
                // um frame de lixo nao derruba a camera que estava boa.
                static int s_layout = 0;   // 0 indeciso, 1 = A(f32), 2 = B(f32), 3 = C(f64) = oficial
                static int s_bad = 0;
                if (want == s_layout) s_bad = 0;
                else if (++s_bad >= 3 || s_layout == 0) { s_layout = want; s_bad = 0; }

                s.camOk = false;
                if (s_layout == 1 && fitA)
                {
                    s.cam = Vec3{ (double)locA[0], (double)locA[1], (double)locA[2] };
                    s.camRot = Vec3{ (double)rotF[0], (double)rotF[1], (double)rotF[2] };
                    s.fov = fovD; s.camOk = true;
                }
                else if (s_layout == 2 && fitB)
                {
                    s.cam = Vec3{ (double)locB[0], (double)locB[1], (double)locB[2] };
                    s.camRot = Vec3{ (double)rotB[0], (double)rotB[1], (double)rotB[2] };
                    s.fov = fovD; s.camOk = true;
                }
                else if (s_layout == 3 && fitC)
                {
                    s.cam = locC;
                    s.camRot = rotC;
                    s.fov = fovD; s.camOk = true;
                }
                static int s_layoutLogged = -1;
                if (s.camOk && s_layoutLogged != s_layout)
                {
                    s_layoutLogged = s_layout;
                    const double dsel = s_layout == 1 ? distA : s_layout == 2 ? distB : distC;
                    char dss[24] = "semPawn";
                    if (dsel <= 1e17) snprintf(dss, sizeof dss, "%.1f", dsel);
                    L("camera: layout %s cc=0x%X fov=%.2f loc=(%.2f,%.2f,%.2f) "
                      "rot=(%.2f,%.2f,%.2f) dPawn=%s\n",
                      s_layout == 1 ? "A(f32)" : s_layout == 2 ? "B(f32)" : "C(f64)",
                      g_off.cameraCache, s.fov, s.cam.x, s.cam.y, s.cam.z,
                      s.camRot.x, s.camRot.y, s.camRot.z, dss);
                }
                // Se NENHUM layout passa, o que esta errado nao e o layout — e a
                // base (cameraCache) ou o PCM. O dump de 0x80 bytes comeca na base,
                // e e a unica coisa que resolve isso offline (12/10 e 03/11 morreram
                // sem ele). Loga uma vez por tentativa, nao por frame; quando o
                // canditato A e o B sao recusados, as duas leituras sao impressas.
                static bool s_dumped = false;
                static int s_nofit = 0;
                if (!s.camOk && !s_dumped)
                {
                    if (++s_nofit >= 30)
                    {
                        s_dumped = true;
                        char hex[3 * 0x80 + 1] = {};
                        for (int i = 0; i < 0x80; ++i)
                            snprintf(hex + i * 3, 4, "%02X ", camBuf[i]);
                        L("camera: NENHUM layout vale (30 ciclos) cc=0x%X pov=0x%llX "
                          "ref=%s(%.1f,%.1f,%.1f)\n"
                          "  A: loc=(%.3f,%.3f,%.3f) mag=%.3f rot=(%.2f,%.2f,%.2f) fit=%d\n"
                          "  B: loc=(%.3f,%.3f,%.3f) mag=%.3f rot=(%.2f,%.2f,%.2f) fit=%d\n"
                          "  cc raw: %s\n",
                          g_off.cameraCache, (unsigned long long)pov,
                          g_camRefOk ? "ok" : "SEM ", g_camRef.x, g_camRef.y, g_camRef.z,
                          locA[0], locA[1], locA[2], magA, rotF[0], rotF[1], rotF[2], (int)fitA,
                          locB[0], locB[1], locB[2], magB, rotB[0], rotB[1], rotB[2], (int)fitB,
                          hex);
                    }
                }
                else if (s.camOk) s_nofit = 0;

                // VARREDURA de calibracao (1x): o CameraCache lido nao tem NENHUMA
                // coordenada de mundo em 0x80 bytes (sai 1.0/0.5/80.0, nada perto do
                // pawn) — entao o PCM ou o offset cameraCache esta errado. Em vez de
                // chutar, procura a posicao da camera onde ela tem que estar: perto
                // do proprio pawn (dist < 1500), como float (4B) e como double (8B).
                static bool s_scanDone = false;
                if (s_dumped && !s_scanDone && g_camRefOk)
                {
                    s_scanDone = true;
                    int hits = 0;
                    auto scan = [&](const char* who, uintptr_t base, uintptr_t len) {
                        unsigned char b[0x100];
                        for (uintptr_t off = 0; off + 12 <= len && hits < 8; off += 0x100)
                        {
                            const int n = (int)((len - off) < 0x100 ? (len - off) : 0x100);
                            if (!mrv::comm::read_buf(base + off, b, n)) break;
                            for (int i = 0; i + 12 <= n; i += 4)
                            {
                                float v[3]; memcpy(v, b + i, 12);
                                if (std::abs(v[0]) > 1e5f || std::abs(v[1]) > 1e5f || std::abs(v[2]) > 1e5f)
                                    continue;
                                const double d = std::abs((double)v[0] - g_camRef.x) +
                                                  std::abs((double)v[1] - g_camRef.y) +
                                                  std::abs((double)v[2] - g_camRef.z);
                                if (d <= 1500.0 && d >= 1.0)
                                {
                                    L("cam-scan: %s+0x%llX f=(%.1f,%.1f,%.1f) dPawn=%.1f\n",
                                      who, (unsigned long long)(off + i), v[0], v[1], v[2], d);
                                    if (++hits >= 8) return;
                                    i += 24;   // nao reporta o mesmo bloco de novo
                                }
                            }
                            for (int i = 0; i + 24 <= n; i += 8)
                            {
                                double v[3]; memcpy(v, b + i, 24);
                                if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))
                                    continue;
                                if (std::abs(v[0]) > 1e5 || std::abs(v[1]) > 1e5 || std::abs(v[2]) > 1e5)
                                    continue;
                                const double d = std::abs(v[0] - g_camRef.x) +
                                                  std::abs(v[1] - g_camRef.y) +
                                                  std::abs(v[2] - g_camRef.z);
                                if (d <= 1500.0 && d >= 1.0)
                                {
                                    L("cam-scan: %s+0x%llX d=(%.1f,%.1f,%.1f) dPawn=%.1f\n",
                                      who, (unsigned long long)(off + i), v[0], v[1], v[2], d);
                                    if (++hits >= 8) return;
                                    i += 40;
                                }
                            }
                        }
                    };
                    scan("pcm", pcm, 0x4000);
                    scan("pc", pc, 0x1000);
                    if (!hits)
                    {
                        L("cam-scan: NADA perto do pawn em pcm(0..0x4000) nem pc(0..0x1000) "
                          "— pcm nao e PlayerCameraManager ou a camera nao e ali\n");
                    }
                    else
                    {
                        // ACHOU: a Location e double (FVector3d) e esta em pcm+0x7B0,
                        // enquanto o cache lido usava 0x1D00 — base 0x7B0 - POV(0x10)
                        // = 0x7A0. Confere o conjunto inteiro (loc + rot + fov) antes de
                        // trocar: um hit isolado de posicao nao prova o layout.
                        static const uintptr_t kTry[] = { 0x7A0, 0x1F20, 0x2AB0, 0x3740 };
                        for (uintptr_t ccNew : kTry)
                        {
                            unsigned char t[0x60] = {};
                            if (!mrv::comm::read_buf(pcm + ccNew, t, sizeof(t))) continue;
                            Vec3 camL{}, camR{}; float F = 0.f;
                            memcpy(&camL, t + 0x10, 24);
                            memcpy(&camR, t + 0x28, 24);
                            memcpy(&F, t + 0x40, 4);
                            const double dL = std::abs(camL.x - g_camRef.x) + std::abs(camL.y - g_camRef.y) +
                                              std::abs(camL.z - g_camRef.z);
                            const bool ok = F > 50.f && F < 170.f && rotOk(camR.x, camR.y, camR.z) &&
                                            dL < 1500.0 && dL >= 1.0;
                            if (!ok) continue;
                            char hex[3 * 0x60 + 1] = {};
                            for (int i = 0; i < 0x60; ++i) snprintf(hex + i * 3, 4, "%02X ", t[i]);
                            L("camera: BASE CERTA cameraCache=0x%X (lido 0x%X) loc=(%.1f,%.1f,%.1f) "
                              "rot=(%.2f,%.2f,%.2f) fov=%.2f dPawn=%.1f\n"
                              "  raw: %s\n",
                              (unsigned)ccNew, g_off.cameraCache, camL.x, camL.y, camL.z, camR.x, camR.y, camR.z, F,
                              dL, hex);
                            g_off.cameraCache = (int)ccNew;
                            s.cam = camL; s.camRot = camR; s.fov = F; s.camOk = true;
                            s_layout = 3;
                            break;
                        }
                    }
                }
            }
        }

        // ---- ControlRotation: offset CONFIRMADO 0x208 ----
        // NAO descobrir automaticamente — encontra offsets errados (ex: 0x798 = PawnPrivate)
        if (PtrOk(pc) && g_off.ctrlRotOff < 0)
        {
            // valida que 0x208 tem um FRotator plausivel
            unsigned char crBuf[24] = {};
            if (mrv::comm::read_buf(pc + 0x208, crBuf, 24))
            {
                Vec3 cr{};
                memcpy(&cr, crBuf, 24);
                if (std::abs(cr.x) <= 90.0 && std::abs(cr.y) <= 360.0 && std::abs(cr.z) <= 360.0)
                {
                    g_off.ctrlRotOff = 0x208;
                    L("ctrlrot: FIXO off=0x208 (p=%.2f y=%.2f)\n", cr.x, cr.y);
                }
                else
                {
                    // fallback: varre 0x280..0x300 (range tipico de ControlRotation)
                    for (int off = 0x280; off <= 0x300; off += 8)
                    {
                        if (!mrv::comm::read_buf(pc + off, crBuf, 24)) continue;
                        memcpy(&cr, crBuf, 24);
                        if (std::abs(cr.x) <= 90.0 && std::abs(cr.y) <= 360.0 && std::abs(cr.z) <= 360.0)
                        {
                            g_off.ctrlRotOff = off;
                            L("ctrlrot: SCAN off=0x%X (p=%.2f y=%.2f)\n", off, cr.x, cr.y);
                            break;
                        }
                    }
                }
            }
        }

        // ---- ligacao actor -> PlayerState (fonte de posicao dos outros) ----
        {
            LARGE_INTEGER a{}, b{};
            QueryPerformanceCounter(&a);
            RefreshLinks(world);
            QueryPerformanceCounter(&b);
            Stg(g_stgLinks, a, b);
        }

        // ---- fonte autoritativa: GameState -> PlayerArray ----
        uintptr_t gs = 0;
        mrv::comm::try_read<uintptr_t>(world + Off::GameState, gs);
        // o PlayerState do jogador local sai do proprio controller: e a chave para
        // reconhecer o PlayerArray (e para saber quem e "voce") sem chutar offset
        uintptr_t myPS = 0;
        if (PtrOk(gs))
        {
            static unsigned char gb[0x1000];
            if (mrv::comm::read_buf(gs, gb, sizeof(gb)))
            {
                // Escaneia candidatos e escolhe o MELHOR, validado pela ENTITY LIST:
                // um PlayerArray so e confiavel se os elementos dele forem os
                // PlayerState reais dos atores ligados (match). Sem essa validacao o
                // scan adotava offsets parecidos (ex.: 0x5C8 = 0 matches) e travava
                // pos=0/vida=0/ossos=0 pra sempre (bug do joiner/mundo trocado).
                struct Cand { int off; std::vector<uintptr_t> els; uintptr_t anchor; int psOk; int match; };
                std::vector<Cand> cands;

                // PlayerState reais dos atores (RefreshLinks roda logo acima)
                std::vector<uintptr_t> linkPSs;
                linkPSs.reserve(g_links.size());
                for (const auto& l : g_links) linkPSs.push_back(l.ps);
                const bool linkOk = linkPSs.size() >= 4;

                auto contaMatch = [&](const std::vector<uintptr_t>& els) {
                    if (!linkOk) return -1;              // validacao indisponivel: neutro
                    int m = 0;
                    for (auto v : els)
                        for (auto s : linkPSs)
                            if (v == s) { ++m; break; }
                    return m;
                };

                auto coleta = [&](int off) {
                    uintptr_t d = 0; int32_t n = 0;
                    if (off + 16 > 0x1000) return;
                    memcpy(&d, gb + off, 8);
                    memcpy(&n, gb + off + 8, 4);
                    if (!PtrOk(d) || n < 1 || n > 128) return;
                    std::vector<uintptr_t> els(n);
                    if (!mrv::comm::read_buf(d, els.data(), (DWORD)(n * 8))) return;
                    for (int i = 0; i < n; ++i) if (!PtrOk(els[i])) return;
                    uintptr_t anchor = FindMyPS(pc, els);
                    // Quantos elementos SAO PlayerState (pela UClass viva). Isto
                    // substitui a antiga checagem de 'tem FString legivel em +0x7C0':
                    // nesta build o nome e um FName em +0x7B8, entao aquela leitura
                    // so custava 2 ids ao driver por candidato e nao discriminava
                    // nada — foi assim que um TArray de UClass virou 'PlayerArray'.
                    // psOk = -1 quando o pool de nomes ainda nao esta de pe (a
                    // checagem fica neutra em vez de derrubar o ESP).
                    int psOk = g_namesOk ? 0 : -1;
                    if (g_namesOk)
                        for (int i = 0; i < n && i < 8; ++i)
                            if (ObjIsPlayerState(els[i])) ++psOk;
                    Cand c { off, std::move(els), anchor, psOk, 0 };
                    c.match = contaMatch(c.els);
                    cands.push_back(std::move(c));
                };

                // o confirmado (0x720) SEMPRE e coletado: e ele que se AUTO-CURA
                // quando o offset adotado desvia — o match dele volta a ser o maior
                // e o psArray volta pro lugar certo no proximo ciclo.
                coleta(0x720);
                if (g_off.psArray > 0 && g_off.psArray != 0x720 && g_off.psArray + 16 <= 0x1000)
                    coleta(g_off.psArray);

                // escaneia alternativas so quando ninguem bateu com a entity list
                // (ou nao ha candidato); throttle evita varrer o bloco a cada frame
                // enquanto o GameState esta estranho
                bool temMatch = false;
                for (const auto& c : cands) if (c.match > 0) temMatch = true;
                static DWORD s_scanTick = 0;
                const bool precisaScan = cands.empty() || (linkOk && !temMatch);
                if (precisaScan && (cands.empty() || GetTickCount() - s_scanTick > 2000))
                {
                    s_scanTick = GetTickCount();
                    const int aend = 0xA80;
                    if (g_off.arrayCursor >= aend || g_off.arrayCursor < 0x400) g_off.arrayCursor = 0x400;
                    for (int off = g_off.arrayCursor; off + 16 <= aend; off += 8)
                    {
                        g_off.arrayCursor = off + 8;
                        if (off == 0x720 || (g_off.psArray > 0 && off == g_off.psArray)) continue;
                        coleta(off);
                    }
                }
                // escolhe o melhor: eh PlayerState > match > anchor > count
                if (!cands.empty())
                {
                    auto melhor = [](const Cand& a, const Cand& b) {
                        if (a.psOk >= 0 && b.psOk >= 0 && a.psOk != b.psOk) return a.psOk > b.psOk;
                        if (a.match >= 0 && b.match >= 0 && a.match != b.match) return a.match > b.match;
                        const bool aa = PtrOk(a.anchor), ba = PtrOk(b.anchor);
                        if (aa != ba) return aa;
                        return a.els.size() > b.els.size();
                    };
                    Cand* best = &cands[0];
                    for (auto& c : cands) if (melhor(c, *best)) best = &c;

                    // guarda: com entity list saudavel, NUNCA adota offset com
                    // 0 matches — prefer o confirmado ou o atual (transicao)
                    if (linkOk && best->match <= 0)
                    {
                        Cand* conf = nullptr;
                        for (auto& c : cands)
                            if ((c.off == 0x720 || c.off == g_off.psArray) &&
                                (!conf || melhor(c, *conf))) conf = &c;
                        if (conf) best = conf;
                    }

                    psList = best->els;
                    myPS = best->anchor;
                    if (best->psOk == 0)
                    {
                        // Nenhum candidato e PlayerState: isto e o lobby/menu, onde o
                        // GameState tem arrays de UClass espalhados. Inventar jogador
                        // aqui era o 'partida=1' falso com 3 nomes sem posicao.
                        static DWORD s_noPsLog = 0;
                        if (GetTickCount() - s_noPsLog > 4000)
                        {
                            s_noPsLog = GetTickCount();
                            L("psArray: nenhum candidato e PlayerState (off 0x%X, amostra classe='%s')\n",
                              best->off, ClassName(best->els.empty() ? 0 : best->els[0]).c_str());
                        }
                        psList.clear();
                    }
                    else if (best->off != g_off.psArray)
                    {
                        const bool adotar = best->psOk != 0 &&
                                            (!linkOk || best->match > 0 || best->off == 0x720);
                        if (adotar)
                        {
                            L("psArray: %s0x%X -> 0x%X (match=%d/%zu links=%zu)\n",
                              (g_off.psArray > 0 && g_off.psArray != 0x720) ? "auto-cura de " : "",
                              g_off.psArray, best->off, best->match, psList.size(), linkPSs.size());
                            g_off.psArray = best->off;
                        }
                        else
                        {
                            // lixo do scan (0 match): usa a lista NESTE ciclo, mas
                            // NAO guarda o offset — o proximo ciclo re-coleta 0x720
                            static DWORD s_junkLog = 0;
                            if (GetTickCount() - s_junkLog > 3000)
                            {
                                s_junkLog = GetTickCount();
                                L("psArray: mantido 0x%X (cand 0x%X match=0, descartado)\n",
                                  g_off.psArray, best->off);
                            }
                        }
                    }
                    static int s_lastLogged = -1;
                    if (best->off != s_lastLogged)
                    {
                        s_lastLogged = best->off;
                        L("PlayerArray em GameState+0x%X (count=%zu match=%d meuPS=%s psOk=%d cands=%zu)\n",
                          best->off, psList.size(), best->match, PtrOk(myPS) ? "sim" : "sem anchor",
                          best->psOk, cands.size());
                    }
                }
            }
        }
        if (psList.empty())
        {
            snprintf(stage, sizeof stage, "no PlayerArray (gs=0x%llX meuPS=0x%llX)",
                     (unsigned long long)gs, (unsigned long long)myPS);
            goto done_empty;
        }
        s.inMatch = (int)psList.size() > 1 || PtrOk(pawn);
        s.psCount = (int)psList.size();
        if (psList.size() > 1) g_goodWorld = world;

        // ---- um bloco por PlayerState, e o resto sai dai ----
        {
            LARGE_INTEGER a{}, b{};
            QueryPerformanceCounter(&a);
            blocks.assign(psList.size(), std::vector<unsigned char>());
            for (size_t i = 0; i < psList.size(); ++i)
            {
                blocks[i].resize(PS_BLOCK);
                if (!mrv::comm::read_buf(psList[i] + 0x300, blocks[i].data(), PS_BLOCK))
                    blocks[i].assign(PS_BLOCK, 0);
            }
            QueryPerformanceCounter(&b);
            Stg(g_stgBlocks, a, b);
            Stg(g_stgPre, t0, a);   // mundo + GameState + PlayerArray + camera ate aqui
        }

        // ps -> pawn: MELHOR ESFORCO. No client o PlayerState dos OUTROS jogadores
        // nao replica o pawn, entao isto pode falhar sem invalidar nada: a posicao
        // vem dos links actor->PlayerState (RefreshLinks).
        if (PtrOk(pawn) && g_off.psPawn < 0 && !g_off.psPawnTried)
        {
            g_off.psPawnTried = true;
            const int known = (int)Off::PawnPrivate;
            if (known >= 0x300 && known < 0x300 + PS_BLOCK)
            {
                const int o = known - 0x300;
                for (size_t i = 0; i < blocks.size(); ++i)
                {
                    uintptr_t v = 0;
                    memcpy(&v, blocks[i].data() + o, 8);
                    if (v == (uintptr_t)pawn)
                    {
                        g_off.psPawn = known;
                        L("PlayerState->pawn: offset conhecido +0x%X bateu (jogador %zu)\n", known, i);
                        break;
                    }
                }
            }
            if (g_off.psPawn < 0)
            {
                for (size_t i = 0; i < blocks.size() && g_off.psPawn < 0; ++i)
                {
                    const unsigned char* b = blocks[i].data();
                    for (int o = 0; o + 8 <= PS_BLOCK; o += 8)
                    {
                        uintptr_t v = 0;
                        memcpy(&v, b + o, 8);
                        if (v == (uintptr_t)pawn)
                        {
                            g_off.psPawn = 0x300 + o;
                            L("PlayerState->pawn: descoberto +0x%X (jogador %zu)\n", g_off.psPawn, i);
                            break;
                        }
                    }
                }
            }
            if (g_off.psPawn < 0) L("PlayerState->pawn: nao replica no client; posicao vira dos links\n");
        }

        // pawn -> RootComponent
        if (PtrOk(pawn) && g_off.pawnRoot < 0)
        {
            const int r = FindRootOffset(pawn, (int)Off::RootComponent);
            if (r > 0)
            {
                g_off.pawnRoot = r;
                L("pawn->RootComponent em +0x%X\n", r);
            }
        }

        // reflexao do processo vivo: a propria UClass diz onde mora
        // PlayerNamePrivate. O header tinha 0x7C0 (validado em build antiga) e
        // nesta build o campo esta em 0x7B8 — foi isso que quebrou os nomes no
        // ESP. So substituimos o valor compilado quando a reflexao confere com
        // o teste de unicidade, senao o header continua valendo.
        // ANDA SÓ QUANDO O NOME ESTA FALTANDO: varrer a cadeia de propriedades e
        // trabalho de driver pesado (foi medido no pico do ciclo) e, com o header
        // entregando nome, ele nao decidiria nada.
        if (!psList.empty() && !g_off.reflName && g_off.namedOk * 2 < g_off.namedTot)
        {
            // throttle: a varredura da cadeia de propriedades custa ~10 ms de driver
            // e o resultado nao muda entre dois ciclos seguidos. Backoff exponencial
            // em falha: sem isso re-tentava a cada 2 s pra sempre (so poluia o log).
            static DWORD s_reflNext = 0;
            static int s_reflFails = 0;
            const DWORD ag = GetTickCount();
            if (ag >= s_reflNext)
            {
                s_reflNext = ag + (s_reflFails == 0 ? 2000 :
                                   s_reflFails == 1 ? 8000 :
                                   s_reflFails == 2 ? 30000 : 120000);
                int o = -1, sz = 0;
            if (ReflFind(psList[0], "PlayerNamePrivate", o, &sz) &&
                o >= 0x300 && o + 0x18 <= 0x300 + PS_BLOCK)
            {
                char nm[32][40];
                const int uniq = blocks.size() >= 2 ? GatherNames(blocks, o, nm, 32) : 1;
                if (uniq >= (int)blocks.size() - 1)
                {
                    if (o != (int)Off::PlayerNamePrivate)
                        L("nome: header 0x%X DESLOCADO, reflexao diz 0x%X\n",
                          (unsigned)Off::PlayerNamePrivate, (unsigned)o);
                    g_off.psName = o;
                    g_off.reflName = true;
                    s_reflFails = 0;
                    L("nome: reflexao PlayerState::PlayerNamePrivate=+0x%X tamanho 0x%X (%d unicos de %d)\n",
                      o, (unsigned)sz, uniq, (int)blocks.size());
                }
                else
                {
                    if (s_reflFails < 4) ++s_reflFails;
                    L("nome: reflexao deu +0x%X mas so %d unicos de %d — fica o scanner\n",
                      o, uniq, (int)blocks.size());
                }
            }
            else
            {
                if (s_reflFails < 4) ++s_reflFails;
                // Sem esta linha a falha era muda: o ESP ficava sem nome e o log nao
                // dizia NEM que a reflexao tinha tentado. A classe vai junto porque
                // "nao respondeu" pode ser duas coisas bem diferentes: um ps que nao
                // e PlayerState nenhum, ou um PlayerState cuja cadeia quebrou.
                L("nome: reflexao nao respondeu PlayerNamePrivate (ps=0x%llX obj='%s' classe='%s')\n",
                  (unsigned long long)psList[0], ObjName(psList[0]).c_str(),
                  ClassName(psList[0]).c_str());
            }
            }
        }

        if (g_off.psName < 0) g_off.psName = ResolveNameOffset(blocks);

        // time / vivo / heroi: mesma ideia — a UClass do proprio PlayerState diz
        // onde esta cada campo. O header so segura o valor ate a reflexao
        // responder (e os checks abaixo continuam validando o resultado).
        if (!psList.empty())
        {
            int o = -1;
            if (!g_off.reflTeam && ReflFind(psList[0], "OriginalTeamID", o) &&
                o >= 0x300 && o + 4 <= 0x300 + PS_BLOCK)
            {
                g_off.psTeam = o; g_off.reflTeam = true;
                L("time: reflexao PlayerState::OriginalTeamID=+0x%X (header 0x%X)\n",
                  o, (unsigned)Off::OriginalTeamID);
            }
            if (!g_off.reflAlive && ReflFind(psList[0], "bIsAlive", o) &&
                o >= 0x300 && o + 1 <= 0x300 + PS_BLOCK)
            {
                g_off.psAlive = o; g_off.reflAlive = true;
                L("vivo: reflexao PlayerState::bIsAlive=+0x%X (header 0x%X)\n",
                  o, (unsigned)Off::bIsAlive);
            }
            if (!g_off.reflHero && ReflFind(psList[0], "SelectedHeroID", o) &&
                o >= 0x300 && o + 4 <= 0x300 + PS_BLOCK)
            {
                g_off.psHero = o; g_off.reflHero = true;
                L("heroi: reflexao PlayerState::SelectedHeroID=+0x%X (header 0x%X)\n",
                  o, (unsigned)Off::SelectedHeroID);
            }
        }

        if (g_off.psTeam < 0) g_off.psTeam = ResolveTeamOffset(blocks);

        // re-valida o time: se TODOS os jogadores tem o mesmo valor, o offset
        // nao e o campo de time (algo constante). Força rescan.
        if (g_off.psTeam > 0 && blocks.size() >= 4)
        {
            int32_t first = 0;
            memcpy(&first, blocks[0].data() + (g_off.psTeam - 0x300), 4);
            bool allSame = true;
            for (size_t i = 1; i < blocks.size(); ++i)
            {
                int32_t v = 0;
                memcpy(&v, blocks[i].data() + (g_off.psTeam - 0x300), 4);
                if (v != first) { allSame = false; break; }
            }
            if (allSame)
            {
                L("time: offset 0x%X constante (=%d) para todos — invalidando\n",
                  g_off.psTeam, first);
                g_off.psTeam = -1;
                g_off.teamCursor = 0x300;
                g_off.psTeam = ResolveTeamOffset(blocks);
            }
        }

        // vivo / heroi: so aceita os offsets documentados se separarem morto-vivo
        if (g_off.psAlive < 0)
        {
            const int known = (int)Off::bIsAlive;
            if (known >= 0x300 && known < 0x300 + PS_BLOCK)
            {
                int zeros = 0, ones = 0;
                for (size_t i = 0; i < blocks.size(); ++i)
                {
                    const unsigned char v = blocks[i].data()[known - 0x300];
                    if (v == 0) ++zeros; else if (v == 1) ++ones;
                }
                if (ones >= 1 && (zeros + ones) == (int)blocks.size())
                {
                    g_off.psAlive = known;
                    L("bIsAlive em PlayerState+0x%X (%d vivos, %d mortos)\n", known, ones, zeros);
                }
            }
            if (g_off.psAlive < 0) g_off.psAlive = 0; // 0 = nao resolvido, mostra todos
        }
        if (g_off.psHero < 0)
        {
            const int known = (int)Off::SelectedHeroID;
            if (known >= 0x300 && known + 4 <= 0x300 + PS_BLOCK)
            {
                int32_t v = 0;
                memcpy(&v, blocks[0].data() + (known - 0x300), 4);
                // ids de heroi desta build sao 4 digitos (1020..1058) — o limite
                // antigo de 200 rejeitava TODOS e o ESP ficava sem o id
                if (v >= 0 && v < 5000) g_off.psHero = known;
            }
            if (g_off.psHero < 0) g_off.psHero = 0;
        }

        // ---- monta o snapshot ----
        s.actorCount = (int)psList.size();

        // --psdump: janela crua (hex) p/ validar offsets duvidosos no vivo
        if (g_psDump && !psList.empty() && blocks.size() == psList.size())
        {
            static DWORD s_lastRaw = 0;
            const DWORD rn = GetTickCount();
            if (rn - s_lastRaw > 8000)
            {
                s_lastRaw = rn;
                const int n = (int)psList.size() < 3 ? (int)psList.size() : 3;
                auto hx = [](const unsigned char* b, int off, int len, std::string& s) {
                    char t[8];
                    for (int k = 0; k < len; ++k) { snprintf(t, sizeof t, "%02X", b[off - 0x300 + k]); s += t; }
                };
                for (int i = 0; i < n; ++i)
                {
                    const unsigned char* b = blocks[i].data();
                    std::string s1, s2, s3;
                    hx(b, 0x8A0, 0x20, s1);  // SelectedHeroID/Virtual/UID/Controlled/Sculpt
                    hx(b, 0x998, 0x18, s2);  // ai/isTrain(/zombie)/respawn/bools/mosTeamID
                    hx(b, 0x9E8, 0x48, s3);  // ImGuiNetwork, KillScore..BattleUID (stats)
                    L("psraw ps=0x%llX [8A0+20]=%s [998+18]=%s [9E8+48]=%s\n",
                      (unsigned long long)psList[i], s1.c_str(), s2.c_str(), s3.c_str());
                    // prova do nome: os bytes crus do campo + o que a pool devolve.
                    // Sem isto o 'nome vazio' nao dizia se o offset estava errado ou
                    // se era a decodificacao (FString x FName) que tinha mudado.
                    if (g_off.psName >= 0x300 && g_off.psName < 0x300 + PS_BLOCK)
                    {
                        std::string rawN;
                        hx(b, g_off.psName, 10, rawN);
                        char nm[40] = {};
                        BlockName(b + (g_off.psName - 0x300),
                                  PS_BLOCK - (g_off.psName - 0x300), 0, nm, 40);
                        L("psraw-nome ps=0x%llX +0x%X raw=%s obj='%s' -> '%s'\n",
                          (unsigned long long)psList[i], g_off.psName, rawN.c_str(),
                          ObjName(psList[i]).c_str(), nm);
                    }
                }
                // janela extra (0xE50..0xF20) do primeiro player — GS/GM/espectador
                unsigned char fb[0xD0] = {};
                if (mrv::comm::read_buf(psList[0] + 0xE50, fb, sizeof(fb)))
                {
                    std::string s; char t[8];
                    for (int k = 0; k < 0xD0; ++k) { snprintf(t, sizeof t, "%02X", fb[k]); s += t; }
                    L("psraw-ext ps=0x%llX [E50+D0]=%s\n", (unsigned long long)psList[0], s.c_str());
                }
            }
        }

        // anchor do "voce": a camera fica nos olhos do NOSSO pawn, entao o actor de
        // player mais proximo dela e quem somos nos. Recalcula so quando o hint morre.
        {
            bool hintVivo = false;
            for (const auto& l : g_links) if (l.root == s_rootHint) { hintVivo = true; break; }
            if (s.camOk && (s_rootHint == 0 || !hintVivo))
            {
                double best = 400.0 * 400.0;
                uintptr_t bestRoot = 0;
                for (const auto& l : g_links)
                {
                    bool ehPlayer = false;
                    for (uintptr_t ps : psList) if (ps == l.ps) { ehPlayer = true; break; }
                    if (!ehPlayer) continue;
                    Vec3 t{};
                    if (!RootWorldPos(l.root, t)) continue;
                    const double dd = (t.x - s.cam.x) * (t.x - s.cam.x) + (t.y - s.cam.y) * (t.y - s.cam.y)
                                      + (t.z - s.cam.z) * (t.z - s.cam.z);
                    if (dd < best) { best = dd; bestRoot = l.root; }
                }
                if (bestRoot)
                {
                    s_rootHint = bestRoot;
                    L("self pela camera: root=0x%llX a %.0f uu\n", (unsigned long long)bestRoot, std::sqrt(best));
                }
            }
        }

        {
        LARGE_INTEGER a{};
        QueryPerformanceCounter(&a);
        g_off.namedOk = g_off.namedTot = 0;
        for (size_t i = 0; i < psList.size(); ++i)
        {
            Player p;
            p.ps = psList[i];
            const unsigned char* b = blocks[i].data();

            if (g_off.psName > 0)
            {
                // O texto de um FString mora em outro lugar do heap: decodificar
                // custa UMA ida ao driver por nome. O apelido de um jogador nao muda
                // em partida, entao guarda por 5 s e o resto dos ciclos so copia.
                static std::unordered_map<uintptr_t, std::pair<std::string, ULONGLONG>> s_nc;
                const ULONGLONG nowT = GetTickCount64();
                if (s_nc.size() > 256) s_nc.clear();
                auto it = s_nc.find(p.ps);
                if (it == s_nc.end() || nowT - it->second.second > 5000)
                {
                    char nm[40] = {};
                    BlockName(b + (g_off.psName - 0x300),
                              PS_BLOCK - (g_off.psName - 0x300), 0, nm, 40);
                    if (it == s_nc.end()) it = s_nc.emplace(p.ps, std::make_pair(std::string(), 0ULL)).first;
                    it->second.first = nm;
                    it->second.second = nowT;
                }
                snprintf(p.name, sizeof p.name, "%s", it->second.first.c_str());
            }
            ++g_off.namedTot;
            if (p.name[0]) ++g_off.namedOk;

            if (g_off.psTeam > 0)
            {
                int32_t v = 0;
                memcpy(&v, b + (g_off.psTeam - 0x300), 4);
                p.team = v;
            }
            if (g_off.psAlive > 0) p.alive = b[g_off.psAlive - 0x300] != 0;
            if (g_off.psHero > 0)
            {
                int32_t hid = 0;
                memcpy(&hid, b + (g_off.psHero - 0x300), 4);
                p.hero = std::to_string(hid);
            }

            // stats do PlayerState: offsets EXATOS do dump de reflexao do PROPRIO
            // build vivo (S10.5, GObjects-Dump-WithProperties.txt) — ver offsets.hpp.
            {
                auto gi32 = [&](uintptr_t off) { int32_t v = 0; memcpy(&v, b + (off - 0x300), 4); return v; };
                auto gf32 = [&](uintptr_t off) { float v = 0.f; memcpy(&v, b + (off - 0x300), 4); return v; };
                p.kills = gi32(Off::KillScore);
                p.deaths = gi32(Off::DeathScore);
                p.assists = gi32(Off::AssistScore);
                p.streak = gi32(Off::KillStreak);
                p.score = gi32(Off::GameplayScore);
                p.rank = gi32(Off::GameplayRank);
                p.dmg = gf32(Off::TotalDamage);
                p.heal = gf32(Off::TotalHeal);
                p.hitRate = gf32(Off::MainHitRate);
                p.heroDmg = gf32(Off::TotalHeroDamage);
                p.lastBlow = gi32(Off::LastBlowHero);
                p.sculptId = gi32(Off::SculptID);
                p.showHeroId = gi32(Off::ShowHeroID);
                p.selHeroUid = gi32(Off::SelectedHeroUID);
                p.online = gi32(Off::OnlineStatus);
                p.canPick = b[Off::bCanChooseHero - 0x300] ? 1 : 0;
                memcpy(&p.respawnTime, b + (Off::CharacterReSpawnTime - 0x300), 8);
                p.aiDiff = gi32(Off::AIDifficulty);
                p.isTrain = b[Off::IsTrainAI - 0x300] ? 1 : 0;
                p.battleUid = gi32(Off::BattleUID);
                p.statsOk = true;
            }

            if (g_off.psPawn > 0)
            {
                uintptr_t v = 0;
                memcpy(&v, b + (g_off.psPawn - 0x300), 8);
                if (PtrOk(v)) p.pawn = v;
            }

            // campos alem do bloco lido (0xB00): GS/GM/espectador. Leitura extra
            // so quando alguma opcao que os usa esta ligada (ou no --psdump).
            if ((g_cfg.statsSpectated || g_cfg.statsPtrs || g_psDump) && p.ps)
            {
                unsigned char fb[0xD0] = {};
                if (mrv::comm::read_buf(p.ps + 0xE50, fb, sizeof(fb)))
                {
                    memcpy(&p.pGameState, fb + (Off::MarvelGameState - 0xE50), 8);
                    memcpy(&p.pGameMode, fb + (Off::MarvelGameMode - 0xE50), 8);
                    p.beSpectated = fb[Off::bAllowBeSpectated - 0xE50] ? 1 : 0;
                }
            }

            // posicao: vem do ACTOR deste PlayerState (actor->PlayerState replica;
            // PlayerState->pawn dos outros jogadores NAO replica no client).
            // Se houver mais de um ActorLink para o mesmo PlayerState (ex.: corpo antigo
            // ou entidade de habilidade), prefere o pawn atual ou um ator com posicao/HP validos.
            const ActorLink* link = nullptr;
            Vec3 bestPos{};
            bool bestPosOk = false;
            int bestScore = -1;
            for (const auto& l : g_links)
            {
                if (l.ps != p.ps) continue;
                // probe cacheado (500 ms): evita RootWorldPos+ReadHpAsc+HeroNameOf
                // no driver para cada link a cada ciclo (era o pico de 37 ms)
                ProbeLinkRoot(l.actor, l.root);
                const LinkProbe* pr = ProbeOf(l.actor);
                int score = 0;
                Vec3 t{}; bool tOk = false;
                if (pr) { t = pr->pos; tOk = pr->posOk; score = tOk ? 1 : 0; }
                else { tOk = RootWorldPos(l.root, t); score = tOk ? 1 : 0; }
                if (p.pawn != 0 && l.actor == p.pawn) score += 100;
                if (pr && pr->hpOk && pr->hp > 0.5) score += 20;
                else if (!pr && tOk)
                {
                    double hCur = 0, hMx = 0;
                    if (ReadHpAsc(l.actor, hCur, hMx) && hCur > 0.5) score += 20;
                }
                if (pr ? pr->temHero : (!HeroNameOf(l.actor).empty())) score += 10;
                if (score > bestScore)
                {
                    bestScore = score;
                    link = &l;
                    bestPos = t;
                    bestPosOk = tOk;
                    if (score >= 120) break;
                }
            }
            if (link)
            {
                p.actor = link->actor;
                p.root = link->root;
                if (bestPosOk) { p.pos = bestPos; p.posOk = true; }
            }
            if (!p.posOk && p.pawn && g_off.pawnRoot > 0)
            {
                // fallback: caminho antigo pelo pawn so (funciona no nosso proprio)
                uintptr_t root = 0;
                if (mrv::comm::try_read<uintptr_t>(p.pawn + g_off.pawnRoot, root) && PtrOk(root))
                {
                    p.root = root;
                    Vec3 t{};
                    if (RootWorldPos(root, t)) { p.pos = t; p.posOk = true; }
                }
            }

            p.self = (PtrOk(myPS) && psList[i] == myPS) || (p.pawn != 0 && p.pawn == pawn)
                     || (s_rootHint != 0 && p.root == s_rootHint);
            if (p.self && p.posOk) { g_camRef = p.pos; g_camRefOk = true; }

            // vida: caminho ASC hardcoded — le sempre que houver body, pois algumas entidades
            // (ex.: Luna Snow / bots antes de morrer e renascer) iniciam com bIsAlive == 0
            // mesmo com HP > 0 no ASC.
            const uintptr_t body = p.actor ? p.actor : p.pawn;
            if (body)
            {
                // reusa o probe (<=500 ms) — nao paga 2ª leitura ASC no mesmo ciclo
                const LinkProbe* pr = ProbeOf(body);
                if (pr && pr->hpOk)
                {
                    p.hp = (float)pr->hp; p.hpMax = (float)pr->hpMax;
                    if (!p.alive && pr->hp > 0.5) p.alive = true;
                }
                else
                {
                    double cur = 0, mx = 0;
                    if (ReadHpAsc(body, cur, mx))
                    {
                        p.hp = (float)cur; p.hpMax = (float)mx;
                        if (!p.alive && cur > 0.5) p.alive = true;
                    }
                }
            }
            // LivingState (vivo/morto/respawn): no S10.5 e propriedade do ASC do
            // boneco (actor+0x1BB8 -> asc+0x5A38), nao mais do PlayerState.
            if (body && (g_cfg.statsLiving || g_psDump))
            {
                uintptr_t asc = 0;
                if (mrv::comm::try_read<uintptr_t>(body + Off::AbilitySystemComponent, asc) && PtrOk(asc))
                {
                    unsigned char lv = 0;
                    if (mrv::comm::try_read<unsigned char>(asc + Off::ASC_LivingState, lv))
                        p.living = (int)lv;
                }
            }
            p.heroName = HeroNameOf(p.actor ? p.actor : p.pawn);

            if (p.posOk && s.camOk)
            {
                const double dx = p.pos.x - s.cam.x, dy = p.pos.y - s.cam.y, dz = p.pos.z - s.cam.z;
                p.dist = (float)std::sqrt(dx * dx + dy * dy + dz * dz);
            }
            s.players.push_back(std::move(p));
        }
        LARGE_INTEGER b{};
        QueryPerformanceCounter(&b);
        Stg(g_stgPlayers, a, b);
        }

        // ---- ossos e vida: medidos nos actores, so quando ha personagem ----
        {
            LARGE_INTEGER ba{};
            QueryPerformanceCounter(&ba);
            {
            std::vector<uintptr_t> bodies;
            for (const auto& pl : s.players) if (pl.actor) bodies.push_back(pl.actor);
            if (!bodies.empty())
            {
                static DWORD s_slow = 0;
                const DWORD now = GetTickCount();
                if (g_ascDiag)
                {
                    static DWORD s_diagNext = 0;
                    if (now >= s_diagNext)
                    {
                        s_diagNext = now + 20000;
                        for (int i = 0; i < 2 && i < (int)bodies.size(); ++i) DiagActor(bodies[i]);
                        for (const auto& pl : s.players)
                            L("diag: jogador ps=0x%llX actor=0x%llX name='%s' hero='%s' heroName='%s' "
                              "team=%d alive=%d living=%d self=%d hp=%.0f/%.0f\n",
                              (unsigned long long)pl.ps, (unsigned long long)pl.actor, pl.name,
                              pl.hero.c_str(), pl.heroName.c_str(), pl.team, (int)pl.alive,
                              pl.living, (int)pl.self, pl.hp, pl.hpMax);
                    }
                }
                // 12 tentativas seguidas nao podem desligar os ossos para sempre:
                // durante o carregamento da partida nenhum actor tem mesh ainda,
                // as 12 queimavam ali e o processo ficava o resto da partida em
                // modo 0 (ossos=0). Esgotou as 12, volta a tentar devagar.
                static DWORD s_boneRetry = 0;
                const bool esgotou = g_off.bonesFails >= 12;
                if (esgotou && !s_boneRetry) s_boneRetry = GetTickCount() + 10000;
                const bool faltaOssos = g_cfg.skeleton &&
                                        (!g_off.bonesTried || g_off.bonesFails > 0) &&
                                        (!esgotou || (long)(GetTickCount() - s_boneRetry) >= 0);
                if (faltaOssos && esgotou) s_boneRetry = GetTickCount() + 10000;
                // Backoff medido: uma tentativa de HealthValidate que nao acha a
                // cadeia varre 0x6000 do ASC (~140 ms de driver, pico visto no
                // medidor) e no lobby/nenhum boneco vivo ela NUNCA acha — o leitor
                // pagava isso a cada 1,5 s para sempre. Sem resultado o intervalo
                // dobra ate 8 s; no ciclo em que a cadeia adoita, volta a 1,5 s.
                static DWORD s_period = 1500;
                if (faltaOssos || now - s_slow > s_period)
                {
                    s_slow = now;
                    const bool antes = g_off.hpOk;
                    if (faltaOssos) ResolveBones(bodies[(size_t)(g_off.bonesFails) % bodies.size()]);
                    HealthValidate(s.players);
                    if (!g_off.hpOk && !antes && !faltaOssos)
                        s_period = std::min<DWORD>(s_period * 2, 8000);
                    else if (g_off.hpOk || faltaOssos)
                        s_period = 1500;
                }
            }
            if (g_cfg.skeleton && g_off.bonesMode != 0)
            {
                std::vector<int> ord;
                for (int i = 0; i < (int)s.players.size(); ++i)
                    if (s.players[i].posOk && s.players[i].alive && s.players[i].actor) ord.push_back(i);
                std::sort(ord.begin(), ord.end(),
                          [&](int a, int b) { return s.players[a].dist < s.players[b].dist; });
                const int lim = std::min<int>(g_cfg.boneMax, (int)ord.size());
                for (int k = 0; k < lim; ++k) AttachBones(s.players[ord[k]]);
                // prova numerica dos ossos (depois do attach, que e onde p.bones
                // enche): quantos ossos e a distancia de dois deles ate a posicao
                // medida do actor. "ossos=10" sozinho nao dizia se o esqueleto era
                // valido ou lixo longe do boneco.
                if (g_ascDiag)
                {
                    static DWORD s_boneDiagNext = 0;
                    const DWORD bn = GetTickCount();
                    if (bn >= s_boneDiagNext)
                    {
                        s_boneDiagNext = bn + 20000;
                        for (const auto& pl : s.players)
                        {
                            if (pl.bones.empty()) continue;
                            const Vec3& b0 = pl.bones.front();
                            const Vec3& bm = pl.bones[pl.bones.size() / 2];
                            auto d3 = [&](const Vec3& a) {
                                const double dx = a.x - pl.pos.x, dy = a.y - pl.pos.y, dz = a.z - pl.pos.z;
                                return (float)std::sqrt(dx * dx + dy * dy + dz * dz);
                            };
                            int lig = 0; double soma = 0; float mxP = 0;
                            for (size_t i = 0; i < pl.bones.size() && i < pl.bonePar.size(); ++i)
                            {
                                const int32_t pa = pl.bonePar[i];
                                if (pa < 0 || pa >= (int)pl.bones.size()) continue;
                                const double dx = pl.bones[i].x - pl.bones[pa].x;
                                const double dy = pl.bones[i].y - pl.bones[pa].y;
                                const double dz = pl.bones[i].z - pl.bones[pa].z;
                                const double d = std::sqrt(dx * dx + dy * dy + dz * dz);
                                soma += d; ++lig; if ((float)d > mxP) mxP = (float)d;
                            }
                            L("diag-ossos actor=0x%llX n=%d par=%d d0=%.0f dmeio=%.0f "
                              "lig=%d mediaPai=%.0f maxPai=%.0f "
                              "pos=(%.0f,%.0f,%.0f) b0=(%.0f,%.0f,%.0f)\n",
                              (unsigned long long)pl.actor, (int)pl.bones.size(), (int)pl.bonePar.size(),
                              pl.posOk ? d3(b0) : -1.f, pl.posOk ? d3(bm) : -1.f,
                              lig, lig ? (float)(soma / lig) : 0.f, mxP,
                              pl.pos.x, pl.pos.y, pl.pos.z, b0.x, b0.y, b0.z);
                        }
                    }
                }
            }
            }
            LARGE_INTEGER bb{};
            QueryPerformanceCounter(&bb);
            Stg(g_stgBones, ba, bb);
        }

        // prova de que a vida e real: so um valor vivo se move. Loga cada mudanca.
        {
            static std::vector<std::pair<uintptr_t, float>> s_lastHp;
            for (const auto& pl : s.players)
            {
                if (pl.hp < 0.f) continue;
                bool found = false;
                float prev = -1.f;
                for (auto& e : s_lastHp)
                    if (e.first == pl.ps) { found = true; prev = e.second; e.second = pl.hp; break; }
                if (!found) { s_lastHp.push_back({ pl.ps, pl.hp }); continue; }
                if (prev >= 0.f && std::abs(prev - pl.hp) > 0.01f)
                    L("vida mexeu: %.0f -> %.0f (max %.0f) %s\n", prev, pl.hp, pl.hpMax,
                      pl.self ? "voce" : "outro");
            }
            if (s_lastHp.size() > 64) s_lastHp.clear();
        }

        // classification por time: sem o offset resolvido todo mundo e tratado
        // como inimigo (mostra) em vez de sumir
        {
            int myTeam = -999;
            if (g_off.psTeam > 0)
                for (const auto& p : s.players) if (p.self) myTeam = p.team;
            for (auto& p : s.players)
                p.enemy = p.self ? false : (myTeam == -999 ? true : (p.team != myTeam));
        }

        // ---- player scale (premium): escreve RelativeScale3D nos inimigos ----
        if (g_cfg.playerScale)
        {
            for (auto& p : s.players)
            {
                if (!p.posOk || p.self || !p.enemy || !p.root) continue;
                double sc[3] = { g_cfg.playerScaleVal, g_cfg.playerScaleVal, g_cfg.playerScaleVal };
                mrv::comm::write_buf(p.root + Off::RelativeScale3D, sc, sizeof(sc));
            }
        }

        // ---- engine chams (3D CustomDepth + Stencil no USkeletalMeshComponent) ----
        {
            static int s_cdOff = -1, s_stOff = -1;
            static uint8_t s_cdMask = 0;
            static bool s_cdResolved = false;
            static bool s_chamsWasOn = false;
            if (g_cfg.chams || s_chamsWasOn)
            {
                s_chamsWasOn = g_cfg.chams;
                for (auto& p : s.players)
                {
                    if (p.self || !p.enemy || !p.actor) continue;
                    uintptr_t mesh = 0;
                    if (const ActorParts* pt = PartsFor(p.actor)) mesh = pt->mesh;
                    if (!PtrOk(mesh)) mesh = FindMeshDirect(p.actor);
                    if (!PtrOk(mesh)) continue;
                    if (!s_cdResolved)
                    {
                        s_cdResolved = true;
                        int sz = 0;
                        if (ReflFind(mesh, "bRenderCustomDepth", s_cdOff, &sz) && s_cdOff > 0)
                        {
                            // Tenta ler ByteMask do FBoolProperty; fallback para bit 0 se nao achar
                            uintptr_t c = 0;
                            if (mrv::comm::try_read<uintptr_t>(mesh + 0x10, c) && HeapPtr(c))
                            {
                                for (uintptr_t k : ReflChain(c))
                                {
                                    const std::vector<RProp>* ps = nullptr;
                                    if (!ReflPropsOf(k, &ps)) continue;
                                    for (const RProp& rp : *ps)
                                    {
                                        if (rp.name == "bRenderCustomDepth")
                                        {
                                            uint8_t bm = 0;
                                            if (mrv::comm::try_read<uint8_t>(rp.node + 0x7A, bm) && bm != 0)
                                                s_cdMask = bm;
                                            break;
                                        }
                                    }
                                    if (s_cdMask) break;
                                }
                            }
                            if (!s_cdMask) s_cdMask = 0x01;
                        }
                        ReflFind(mesh, "CustomDepthStencilValue", s_stOff, nullptr);
                        L("chams-refl: mesh=0x%llX cdOff=0x%X mask=0x%02X stOff=0x%X\n",
                          (unsigned long long)mesh, s_cdOff, s_cdMask, s_stOff);
                    }
                    if (s_cdOff > 0 && s_cdMask)
                    {
                        uint8_t cur = 0;
                        if (mrv::comm::try_read<uint8_t>(mesh + s_cdOff, cur))
                        {
                            const bool want = g_cfg.chams && p.alive;
                            const uint8_t next = want ? (uint8_t)(cur | s_cdMask) : (uint8_t)(cur & ~s_cdMask);
                            if (next != cur)
                                mrv::comm::write_buf(mesh + s_cdOff, (void*)&next, 1);
                        }
                    }
                    if (s_stOff > 0 && g_cfg.chams && p.alive)
                    {
                        int32_t stVal = 1;
                        mrv::comm::write_buf(mesh + s_stOff, &stVal, sizeof(stVal));
                    }
                }
            }
        }

        // ---- velocidade + visibilidade (preenchimento p/ aimbot e ESP) ----
        {
            static std::vector<std::pair<uintptr_t, Vec3>> s_prevPos;
            static ULONGLONG s_prevTick = 0;
            const ULONGLONG nowT = GetTickCount64();
            float dt = 0.f;
            if (s_prevTick && nowT > s_prevTick) dt = (float)(nowT - s_prevTick) / 1000.f;
            s_prevTick = nowT;
            if (dt > 0.01f && dt < 0.5f)
            {
                for (auto& p : s.players)
                {
                    if (!p.posOk) continue;
                    bool found = false;
                    for (auto& e : s_prevPos)
                    {
                        if (e.first == p.ps)
                        {
                            const double dx = p.pos.x - e.second.x;
                            const double dy = p.pos.y - e.second.y;
                            const double dz = p.pos.z - e.second.z;
                            p.vx = (float)(dx / dt); p.vy = (float)(dy / dt); p.vz = (float)(dz / dt);
                            p.hasVel = true;
                            e.second = p.pos;
                            found = true;
                            break;
                        }
                    }
                    if (!found) s_prevPos.push_back({ p.ps, p.pos });
                }
                if (s_prevPos.size() > 64) s_prevPos.clear();
            }
            // visibilidade geometrica: o osso/cabeca projeta com depth valido e
            // nenhum outro jogador mais PERTO da camera cobre a mesma direcao de tela
            // (raio cam->cabeca vs cilindro approx dos outros). Barato, sem line trace.
            if (s.camOk)
            {
                Cam camTmp{ s.cam, s.camRot, s.fov };
                CamPrepare(camTmp, 1920, 1080); // focal nao importa p/ depth relativo
                for (auto& p : s.players)
                {
                    if (!p.posOk) { p.vis = false; continue; }
                    Vec3 aimPt = p.pos; aimPt.z += g_cfg.height * 0.92f;
                    if (!p.bones.empty() && p.headBone >= 0 && (size_t)p.headBone < p.bones.size())
                        aimPt = p.bones[p.headBone]; // usa cabeca semibaseada se tem ossos
                    else if (!p.bones.empty()) aimPt = p.bones[0]; // fallback
                    const double dx = aimPt.x - s.cam.x, dy = aimPt.y - s.cam.y, dz = aimPt.z - s.cam.z;
                    const double depth = dx * camTmp.fx + dy * camTmp.fy + dz * camTmp.fz;
                    if (depth < 50.0) { p.vis = false; continue; }
                    bool blocked = false;
                    for (const auto& o : s.players)
                    {
                        if (o.ps == p.ps || !o.posOk) continue;
                        const double ox = o.pos.x - s.cam.x, oy = o.pos.y - s.cam.y, oz = o.pos.z - s.cam.z;
                        const double odepth = ox * camTmp.fx + oy * camTmp.fy + oz * camTmp.fz;
                        if (odepth >= depth - 50.0) continue; // so bloqueia quem esta mais perto
                        const double dot = (ox*dx + oy*dy + oz*dz) / (std::sqrt(ox*ox+oy*oy+oz*oz) * std::sqrt(dx*dx+dy*dy+dz*dz));
                        if (dot > 0.95) { blocked = true; break; } // ~18 graus = cobertura mais ampla
                    }
                    p.vis = !blocked;
                }
            }
        }
    }

    QueryPerformanceCounter(&t1);
    s.cycleMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    if (!stage[0]) snprintf(s.stage, sizeof s.stage, "ok");
    else strcpy(s.stage, stage);
    {
        std::lock_guard<std::mutex> lk(g_snapMtx);
        g_snapIdx ^= 1;  // toggle between 0 and 1
        g_snap[g_snapIdx] = std::make_shared<const Snapshot>(std::move(s));
    }
    return;

done_empty:
    QueryPerformanceCounter(&t1);
    s.cycleMs = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    strcpy(s.stage, stage[0] ? stage : "idle");
    {
        std::lock_guard<std::mutex> lk(g_snapMtx);
        g_snap[g_snapIdx] = std::make_shared<const Snapshot>(std::move(s));
    }
}

static DWORD WINAPI ReaderThread(LPVOID)
{
    DWORD lastLog = 0;
    uintptr_t poolRva = Off::NamePool;
    InitNamePool(mrv::comm::base_address);
    while (g_running)
    {
        ReadCycle();
        // auto-update em runtime: se o resolve/watchdog trocou o NamePool,
        // re-inicializa o pool (mesma thread do ReadCycle — sem race em g_blocks)
        if (Off::NamePool != poolRva)
        {
            poolRva = Off::NamePool;
            if (InitNamePool(mrv::comm::base_address))
                L("nomes: re-init pos auto-update (RVA 0x%llX)\n", (unsigned long long)poolRva);
        }
        mrv::au::watchdog_tick();
        const DWORD now = GetTickCount();
        if (now - lastLog > 4000)
        {
            lastLog = now;
            int npos = 0, nbon = 0, nhp = 0, nnm = 0;
            std::shared_ptr<const Snapshot> pub;
            {
                std::lock_guard<std::mutex> lk(g_snapMtx);
                pub = g_snap[g_snapIdx];
            }
            if (pub)
                for (const auto& p : pub->players)
                {
                    if (p.posOk) ++npos;
                    if (!p.bones.empty()) ++nbon;
                    if (p.hp >= 0.f) ++nhp;
                    if (p.name[0]) ++nnm;
                }
            L("ciclo: %s | partida=%d camera=%d jogadores=%d nomes=%d pos=%d ossos=%d(modo %d) vida=%d links=%d/%d varridos psArray=0x%X psName=0x%X "
              "psTeam=0x%X vivo=0x%X raiz=0x%X comps=0x%X cst=0x%X n=%d self=0x%llX %.1fms | pico 4s: pre %.1f links %.1f blocos %.1f jogadores %.1f ossos/vida %.1f\n",
              pub && pub->stage[0] ? pub->stage : "?",
              pub ? (int)pub->inMatch : 0, pub ? (int)pub->camOk : 0, pub ? (int)pub->players.size() : 0,
              nnm,
              npos, nbon, g_off.bonesMode, nhp,
              (int)g_links.size(), g_linksScanned, g_off.psArray,
              g_off.psName, g_off.psTeam, g_off.psAlive, g_off.pawnRoot,
              g_off.compListOff, g_off.meshCst, g_off.boneCount, (unsigned long long)s_rootHint,
              pub ? pub->cycleMs : 0.0,
              g_stgMax[g_stgPre], g_stgMax[g_stgLinks], g_stgMax[g_stgBlocks],
              g_stgMax[g_stgPlayers], g_stgMax[g_stgBones]);
            for (double& v : g_stgMax) v = 0.0;
            // amostra de nomes (debug de validacao): o que o ESP vai mostrar
            if (pub && !pub->players.empty())
            {
                std::string amostra;
                int n = 0;
                for (const auto& p : pub->players)
                {
                    if (!p.posOk || n >= 4) continue;
                    char linha[176];
                    const std::string nome = p.name[0] ? p.name
                        : (p.heroName.empty() ? "?" : p.heroName);
                    snprintf(linha, sizeof linha, " [%s%s|t=%d%s|%.0fm]",
                        p.self ? "*" : "", nome.c_str(),
                        p.team, p.self ? " meu" : "",
                        p.dist / 100.0);
                    amostra += linha;
                    ++n;
                }
                if (!amostra.empty()) L("show:%s\n", amostra.c_str());
            }
            // --psdump: prova viva dos campos de stats (K/D, dano, rank...)
            if (g_psDump && pub && !pub->players.empty())
            {
                static DWORD s_lastPsDump = 0;
                const DWORD dn = GetTickCount();
                if (dn - s_lastPsDump > 8000)
                {
                    s_lastPsDump = dn;
                    for (const auto& p : pub->players)
                    {
                        if (!p.statsOk) continue;
                        L("psdump ps=0x%llX h=%s hn=%s al=%d tm=%d hp=%.0f K=%d D=%d A=%d S=%d sc=%d rk=%d dmg=%.0f hl=%.0f hr=%.2f hd=%.0f lb=%d skin=%d show=%d uid=%d liv=%d on=%d pk=%d rs=%lld bot=%d tr=%d bu=%d esp=%d gs=0x%llX gm=0x%llX\n",
                          (unsigned long long)p.ps, p.hero.c_str(), p.heroName.c_str(), (int)p.alive, p.team, p.hp,
                          p.kills, p.deaths, p.assists, p.streak, p.score, p.rank,
                          p.dmg, p.heal, p.hitRate, p.heroDmg, p.lastBlow, p.sculptId, p.showHeroId, p.selHeroUid,
                          p.living, p.online, p.canPick, p.respawnTime, p.aiDiff, p.isTrain, p.battleUid,
                          p.beSpectated, (unsigned long long)p.pGameState, (unsigned long long)p.pGameMode);
                    }
                }
            }
            // --psdump no lobby/menu: o PlayerArray fica vazio, mas a entity list ja
            // traz PlayerStates. Passa por eles com a MESMA decodificacao da partida,
            // o que prova nome/time/vivo sem precisar entrar numa match.
            if (g_psDump && (!pub || pub->players.empty()) && !g_links.empty())
            {
                static DWORD s_lastLobby = 0;
                const DWORD ln = GetTickCount();
                if (ln - s_lastLobby > 8000)
                {
                    s_lastLobby = ln;
                    int ok = 0, tot = 0;
                    for (const auto& lk : g_links)
                    {
                        if (!lk.ps) continue;
                        if (tot >= 24) break;
                        ++tot;
                        std::vector<unsigned char> b(PS_BLOCK, 0);
                        if (!RB(lk.ps + 0x300, b.data(), (DWORD)b.size())) continue;
                        char nm[40] = {};
                        if (g_off.psName >= 0x300 && g_off.psName < 0x300 + PS_BLOCK)
                            BlockName(b.data() + (g_off.psName - 0x300),
                                      PS_BLOCK - (g_off.psName - 0x300), 0, nm, 40);
                        int32_t team = -99999;
                        memcpy(&team, b.data() + (Off::OriginalTeamID - 0x300), 4);
                        const int alv = b.data()[Off::bIsAlive - 0x300];
                        if (nm[0]) ++ok;
                        L("lobbydump ps=0x%llX nome='%s' tm=%d al=%d obj='%s'\n",
                          (unsigned long long)lk.ps, nm, team, alv, ObjName(lk.ps).c_str());
                    }
                    L("lobbydump: %d nomes de %d PlayerStates (psName=+0x%X)\n",
                      ok, tot, (unsigned)g_off.psName);
                }
            }
        }
        Sleep(33);
    }
    return 0;
}

// ---------------------------------------------------------------------------
// janela / D3D / DirectComposition
// ---------------------------------------------------------------------------
static HWND g_gameHwnd = nullptr, g_ovlHwnd = nullptr;
static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain1* g_swap = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static IDCompositionDevice* g_dcompDev = nullptr;
static IDCompositionTarget* g_dcompTarget = nullptr;
static IDCompositionVisual* g_dcompVisual = nullptr;
static int g_w = 0, g_h = 0;
static bool g_menuOpen = false;

// --- artes do menu: PNG ao lado do exe, viram SRV no init do D3D. Sem uma
// arte o menu continua desenhando por cima dela, entao falha aqui nao e fatal.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"
static ID3D11ShaderResourceView* g_texMenuBg = nullptr;
static ID3D11ShaderResourceView* g_texHero = nullptr;
static int g_texMenuBgW = 0, g_texMenuBgH = 0, g_texHeroW = 0, g_texHeroH = 0;

static unsigned char* ReadWholeFile(const wchar_t* path, int* size)
{
    const HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return nullptr;
    DWORD sz = GetFileSize(h, nullptr);
    if (sz == INVALID_FILE_SIZE || sz == 0 || sz > 64u * 1024u * 1024u) { CloseHandle(h); return nullptr; }
    unsigned char* buf = (unsigned char*)malloc(sz);
    DWORD got = 0;
    if (!buf || !ReadFile(h, buf, sz, &got, nullptr) || got != sz) { free(buf); CloseHandle(h); return nullptr; }
    CloseHandle(h);
    *size = (int)sz;
    return buf;
}

static void LoadTex(const wchar_t* rel, ID3D11ShaderResourceView** out, int* tw, int* th)
{
    if (!g_dev || *out) return;
    wchar_t exe[MAX_PATH] = L"", path[MAX_PATH + 64] = L"";
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n > 0 && n < MAX_PATH)
    {
        wchar_t* cut = wcsrchr(exe, L'\\');
        if (cut) *cut = 0;
        swprintf(path, sizeof(path) / sizeof(path[0]), L"%s\\%s", exe, rel);
    }
    int sz = 0;
    unsigned char* raw = (n > 0 && n < MAX_PATH) ? ReadWholeFile(path, &sz) : nullptr;
    if (!raw) raw = ReadWholeFile(rel, &sz);
    if (!raw) return;
    int iw = 0, ih = 0, nc = 0;
    unsigned char* px = stbi_load_from_memory(raw, sz, &iw, &ih, &nc, 4);
    free(raw);
    if (!px) return;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = (UINT)iw; td.Height = (UINT)ih; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = px; sd.SysMemPitch = (UINT)iw * 4;
    ID3D11Texture2D* t = nullptr;
    const HRESULT hr = g_dev->CreateTexture2D(&td, &sd, &t);
    stbi_image_free(px);
    if (FAILED(hr) || !t) return;
    D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
    vd.Format = td.Format; vd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    vd.Texture2D.MipLevels = 1;
    const HRESULT hr2 = g_dev->CreateShaderResourceView(t, &vd, out);
    t->Release();
    if (FAILED(hr2) || !*out) return;
    *tw = iw; *th = ih;
}

static void LoadMenuArt()
{
    LoadTex(L"assets\\menu_bg.png", &g_texMenuBg, &g_texMenuBgW, &g_texMenuBgH);
    LoadTex(L"assets\\hero.png", &g_texHero, &g_texHeroW, &g_texHeroH);
}

static void ReleaseMenuArt()
{
    if (g_texMenuBg) g_texMenuBg->Release();
    if (g_texHero) g_texHero->Release();
    g_texMenuBg = nullptr; g_texHero = nullptr;
}
static bool g_clickThrough = true;   // invariante: so falso com o menu aberto
static bool g_menuPlaced = false;
// Em partida o jogo esconde o cursor; com o overlay por cima, NOS somos a janela
// sob o mouse e o DefWindowProc redesenha a seta (o "cursor que nao some"). O
// wndproc le este atomico p/ devolver o cursor ao jogo, tambem com o menu fechado.
static std::atomic<bool> g_inMatch{ false };
static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);

static RECT ClientOnScreen(HWND h)
{
    RECT rc{}; GetClientRect(h, &rc);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    if (cw > 0 && ch > 0)
    {
        POINT a{ rc.left, rc.top }, b{ rc.right, rc.bottom };
        ClientToScreen(h, &a); ClientToScreen(h, &b);
        return RECT{ a.x, a.y, b.x, b.y };
    }
    RECT wrc{}; GetWindowRect(h, &wrc);
    return wrc;
}

static bool CreateDevice()
{
    D3D_FEATURE_LEVEL got;
    const D3D_FEATURE_LEVEL fl[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &g_dev,
                                   &got, &g_ctx);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fl, 2, D3D11_SDK_VERSION, &g_dev, &got,
                               &g_ctx);
    return SUCCEEDED(hr);
}

static void ReleaseRTV()
{
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

static bool BuildRTV()
{
    ID3D11Texture2D* back = nullptr;
    if (FAILED(g_swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    const HRESULT hr = g_dev->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
    return SUCCEEDED(hr);
}

static bool CreateComposition(int w, int h)
{
    IDXGIDevice* dxgiDev = nullptr;
    if (FAILED(g_dev->QueryInterface(IID_PPV_ARGS(&dxgiDev)))) return false;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    bool ok = false;
    if (SUCCEEDED(dxgiDev->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&factory))))
    {
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = w; sd.Height = h;
        sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 3;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        sd.Scaling = DXGI_SCALING_STRETCH;
        IDXGISwapChain1* sc = nullptr;
        if (SUCCEEDED(factory->CreateSwapChainForComposition(g_dev, &sd, nullptr, &sc)) &&
            SUCCEEDED(DCompositionCreateDevice(dxgiDev, IID_PPV_ARGS(&g_dcompDev))) &&
            SUCCEEDED(g_dcompDev->CreateTargetForHwnd(g_ovlHwnd, TRUE, &g_dcompTarget)) &&
            SUCCEEDED(g_dcompDev->CreateVisual(&g_dcompVisual)))
        {
            g_swap = sc;
            if (SUCCEEDED(g_dcompVisual->SetContent(sc)) && SUCCEEDED(g_dcompTarget->SetRoot(g_dcompVisual)) &&
                SUCCEEDED(g_dcompDev->Commit()))
                ok = BuildRTV();
            if (!ok) { sc->Release(); g_swap = nullptr; }
        }
        else if (sc) sc->Release();
    }
    if (factory) factory->Release();
    if (adapter) adapter->Release();
    dxgiDev->Release();
    return ok;
}

// Regra dura deste bloco: com o menu FECHADO o overlay nao toca em nada que
// seja do jogo — nem ShowCursor, nem ClipCursor, nem foreground. O mouse muda de
// dono SO com o menu aberto, e ai o handoff e completo (guarda quem tinha o
// foreground e devolve no fechar). Tomar o foreground e obrigatorio porque a
// Unreal so entrega mouse a janela ativa: sem isso o heroi giraria enquanto o
// usuario arrasta um slider.
static HWND g_prevFg = nullptr;   // dono do foreground antes de abrirmos o menu

// Handoff de foreground por JANELA DE TEMPO, nao por contagem de frames: o loop
// roda a ~250fps, entao "20 tentativas" durava 80ms e o pump desistia antes do
// Windows concretizar a troca. SetForegroundWindow pode mentir (retorna OK e o
// foco volta para nos no frame seguinte), entao o sucesso so vale quando o ALVO
// segura o foco por fg_confirm ms seguidos.
static HWND      g_handoffTo = nullptr;
static ULONGLONG g_handoffUntil = 0;   // ate quando insistir
static ULONGLONG g_handoffNext = 0;    // throttle das tentativas
static ULONGLONG g_handoffHeld = 0;    // desde quando o alvo esta de fato em foco
static const ULONGLONG FG_CONFIRM_MS = 200;
static const ULONGLONG FG_WINDOW_MS = 1500;

static bool TakeForeground(HWND h)
{
    if (!h || !IsWindow(h)) return false;
    const DWORD ft = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const DWORD mt = GetCurrentThreadId();
    const bool attached = ft != mt && AttachThreadInput(ft, mt, TRUE);
    ShowWindow(h, SW_SHOW);
    BringWindowToTop(h);
    SetForegroundWindow(h);
    if (attached) AttachThreadInput(ft, mt, FALSE);
    if (GetForegroundWindow() == h) return true;
    // ultima saida legitima: o proprio mecanismo do shell para trocar de janela
    // (nada de injetar teclas — isso sim seria mexer no input do jogo)
    SwitchToThisWindow(h, TRUE);
    return GetForegroundWindow() == h;
}

static void WantForeground(HWND h)
{
    if (!h || !IsWindow(h)) return;
    g_handoffTo = h;
    const ULONGLONG now = GetTickCount64();
    g_handoffUntil = now + FG_WINDOW_MS;
    g_handoffNext = 0;
    g_handoffHeld = 0;
}

// Devolve/retoma o foreground sem brigar com apps de terceiros.
static void PumpForeground()
{
    if (!g_handoffTo) return;
    const ULONGLONG now = GetTickCount64();
    if (!IsWindow(g_handoffTo)) { g_handoffTo = nullptr; return; }
    const HWND fg = GetForegroundWindow();
    if (fg == g_handoffTo)
    {
        if (!g_handoffHeld) g_handoffHeld = now;
        if (now - g_handoffHeld >= FG_CONFIRM_MS)
        {
            L("foco: entregue e confirmado 0x%llX (%llu ms)\n",
              (unsigned long long)(uintptr_t)g_handoffTo, (unsigned long long)(now - g_handoffHeld));
            g_handoffTo = nullptr;
        }
        return;
    }
    g_handoffHeld = 0;   // o alvo nao segurou — reabre a janela de confirmacao
    if (now >= g_handoffUntil)
    {
        DWORD fp = 0; GetWindowThreadProcessId(fg, &fp);
        L("foco: FALHOU entregar a 0x%llX (fg atual 0x%llX pid=%lu)\n",
          (unsigned long long)(uintptr_t)g_handoffTo, (unsigned long long)(uintptr_t)fg, (unsigned long)fp);
        g_handoffTo = nullptr;
        return;
    }
    if (fg && fg != g_ovlHwnd && fg != g_gameHwnd && fg != g_prevFg)
    {
        L("foco: 0x%llX e de outro app — nao insistir\n", (unsigned long long)(uintptr_t)fg);
        g_handoffTo = nullptr;
        return;
    }
    if (now < g_handoffNext) return;
    g_handoffNext = now + 40;
    TakeForeground(g_handoffTo);
}

static void SetTransparent(bool on)
{
    LONG_PTR ex = GetWindowLongPtrW(g_ovlHwnd, GWL_EXSTYLE);
    if (on) ex |= (LONG_PTR)(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    else    ex &= ~(LONG_PTR)(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    SetWindowLongPtrW(g_ovlHwnd, GWL_EXSTYLE, ex);
    g_clickThrough = on;
}

// Estado do menu fechado: sem ativacao (clique nosso nunca rouba foco). A regiao
// e do gate de primeiro plano (RegionSet/RegionTick): cheia com o jogo na frente
// p/ o CLKFWD reentregar os cliques; vazia quando o jogo nao esta na frente.
static void OverlayPassive()
{
    SetTransparent(true);
}

// Regiao da janela: unico dono. Cheia = ESP/menu visiveis e hit-test nosso (o
// clique chega no wndproc e o CLKFWD o reentrega ao jogo); vazia = nada desenha
// e nada clica — o overlay nao existe fora do jogo. Regiao nula acompanha resize
// sozinha; a vazia e um rect 0x0.
static int g_regionFull = -1;
static void RegionSet(bool full)
{
    if ((int)full == g_regionFull) return;
    g_regionFull = (int)full;
    if (full) SetWindowRgn(g_ovlHwnd, nullptr, TRUE);
    else
    {
        HRGN r = CreateRectRgn(0, 0, 0, 0);
        SetWindowRgn(g_ovlHwnd, r, TRUE);
        DeleteObject(r);
    }
    L("regiao: %s (fg=0x%llX)\n", full ? "cheia" : "vazia",
      (unsigned long long)(uintptr_t)GetForegroundWindow());
}

// Gate de primeiro plano (12/10: "nao quero que renderize fora do jogo"): regiao
// cheia SO com o jogo em primeiro plano ou com o menu (nosso, segurando o foco).
// Trocar de app esvazia; voltar ao jogo (ou ao menu) traz de volta.
static void RegionTick()
{
    const HWND fg = GetForegroundWindow();
    RegionSet(fg == g_gameHwnd || fg == g_ovlHwnd || (g_menuOpen && g_handoffTo));
}

// Quem deve ficar com o mouse quando nao somos nos: o app que tinha o foreground
// antes de abrirmos o menu. O jogo so entra como fallback (o menu pode ter sido
// aberto sobre outro programa).
static HWND FgOwner()
{
    if (g_prevFg && IsWindow(g_prevFg) && g_prevFg != g_ovlHwnd) return g_prevFg;
    return g_gameHwnd;
}

static void MenuSetOpen(ImGuiIO& io, bool open)
{
    if (open == g_menuOpen) return;
    g_menuOpen = open;
    io.MouseDrawCursor = open;   // ponteiro do menu desenhado por nos; a seta do OS e tratada no WM_SETCURSOR
    g_menuPlaced = false;

    if (open)
    {
        HWND now = GetForegroundWindow();
        if (now && now != g_ovlHwnd) g_prevFg = now;
        SetTransparent(false);
        // Menu modal: regiao cheia, NENHUM clique vaza para o jogo enquanto o
        // painel esta na tela (nada de tiro ao clicar no slider).
        RegionSet(true);
        const bool fg = TakeForeground(g_ovlHwnd);
        // Sem ClipCursor aqui: o retangulo de clip e por THREAD e o Windows passa a
        // usar o do dono do foreground. Ao tomarmos o foco o ponteiro fica livre por
        // si so, e o lock do jogo continua intacto no thread dele — voltar o foco e
        // voltar o clip, sem nos metermos nisso.
        if (!fg) WantForeground(g_ovlHwnd);
        L("menu: aberto prevFg=0x%llX fgNosso=%d ex=0x%llX\n",
          (unsigned long long)(uintptr_t)g_prevFg, (int)fg,
          (unsigned long long)(LONG_PTR)GetWindowLongPtrW(g_ovlHwnd, GWL_EXSTYLE));
    }
    else
    {
        OverlayPassive();
        WantForeground(FgOwner());
        L("menu: fechado devolvendo fg para 0x%llX\n", (unsigned long long)(uintptr_t)FgOwner());
    }
}

static void FollowGame()
{
    if (!g_gameHwnd) return;
    RECT want = ClientOnScreen(g_gameHwnd);
    const int w = want.right - want.left, h = want.bottom - want.top;
    if (w < 20 || h < 20) return;
    RECT cur{}; GetWindowRect(g_ovlHwnd, &cur);
    static bool s_loggedGeo = false;
    if (!s_loggedGeo) {
        s_loggedGeo = true;
        RECT wrc{}; GetWindowRect(g_gameHwnd, &wrc);
        L("ovl-geo: gameWin=(%ld,%ld,%ld,%ld) gameClient=(%ld,%ld,%ld,%ld) ovlWin=(%ld,%ld,%ld,%ld) g_wh=(%d,%d)\n",
          wrc.left, wrc.top, wrc.right, wrc.bottom,
          want.left, want.top, want.right, want.bottom,
          cur.left, cur.top, cur.right, cur.bottom, g_w, g_h);
    }
    if (want.left == cur.left && want.top == cur.top && w == g_w && h == g_h) return;
    g_w = w; g_h = h;
    g_menuPlaced = false;   // o menu volta a ser centralizado dentro do novo rect
    SetWindowPos(g_ovlHwnd, HWND_TOPMOST, want.left, want.top, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (g_swap)
    {
        ReleaseRTV();
        if (SUCCEEDED(g_swap->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0))) BuildRTV();
    }
    if (g_dcompDev) g_dcompDev->Commit();
    if (ImGui::GetCurrentContext())
        ImGui::GetIO().DisplaySize = ImVec2((float)w, (float)h);
}

// ---------------------------------------------------------------------------
// desenho
// ---------------------------------------------------------------------------
static ImU32 Col(const ImVec4& c, float a = 1.f)
{
    return IM_COL32((int)(c.x * 255), (int)(c.y * 255), (int)(c.z * 255), (int)(c.w * 255 * a));
}

// linha com "glow": duas passadas, larga e translucida por baixo
static void GlowLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 c, float th)
{
    if (g_cfg.glow) dl->AddLine(a, b, IM_COL32(0, 0, 0, 80), th * 3.2f);
    dl->AddLine(a, b, c, th);
}

// Esqueleto proporcional procedural a partir das bordas da caixa.
// Usado quando os ossos reais falham (mesh culado / CST vazio) — sem isto o
// fallback era um retangulo opaco (blob branco da Luna Snow) e 4 de 17
// personagens ficavam sem esqueleto nenhum. `fat` = estilo chams (membros
// grossos translucidos); senao linha fina premium com glow.
static void ProcSkeleton(ImDrawList* dl, float x1, float y1, float x2, float y2,
                         ImU32 col, float th, bool fat, float limbW)
{
    const float cx = (x1 + x2) * 0.5f;
    const float bw = x2 - x1, bh = y2 - y1;
    if (bw < 4.f || bh < 8.f) return;
    const float headR = Clampf(bh * 0.052f, 2.5f, 16.f);
    const ImVec2 head  { cx, y1 + headR * 1.15f };
    const ImVec2 neck  { cx, y1 + bh * 0.155f };
    const ImVec2 shoL  { x1 + bw * 0.30f, y1 + bh * 0.185f };
    const ImVec2 shoR  { x2 - bw * 0.30f, y1 + bh * 0.185f };
    const ImVec2 elbL  { x1 + bw * 0.175f, y1 + bh * 0.36f };
    const ImVec2 elbR  { x2 - bw * 0.175f, y1 + bh * 0.36f };
    const ImVec2 handL { x1 + bw * 0.135f, y1 + bh * 0.525f };
    const ImVec2 handR { x2 - bw * 0.135f, y1 + bh * 0.525f };
    const ImVec2 chest { cx, y1 + bh * 0.285f };
    const ImVec2 pelv  { cx, y1 + bh * 0.545f };
    const ImVec2 hipL  { x1 + bw * 0.335f, y1 + bh * 0.545f };
    const ImVec2 hipR  { x2 - bw * 0.335f, y1 + bh * 0.545f };
    const ImVec2 kneeL { x1 + bw * 0.335f, y1 + bh * 0.765f };
    const ImVec2 kneeR { x2 - bw * 0.335f, y1 + bh * 0.765f };
    const ImVec2 footL { x1 + bw * 0.335f, y2 - 1.f };
    const ImVec2 footR { x2 - bw * 0.335f, y2 - 1.f };
    const float w = fat ? limbW : th;
    auto seg = [&](ImVec2 a, ImVec2 b) {
        if (fat)
        {
            dl->AddLine(a, b, col, w * 1.45f);
            dl->AddLine(a, b, col, w);
        }
        else GlowLine(dl, a, b, col, w);
    };
    // tronco
    seg(neck, pelv);
    seg(shoL, shoR);
    seg(hipL, hipR);
    seg(shoL, neck); seg(shoR, neck);
    seg(hipL, pelv); seg(hipR, pelv);
    // bracos
    seg(shoL, elbL); seg(elbL, handL);
    seg(shoR, elbR); seg(elbR, handR);
    // pernas
    seg(hipL, kneeL); seg(kneeL, footL);
    seg(hipR, kneeR); seg(kneeR, footR);
    // cabeca
    if (fat) dl->AddCircleFilled(head, headR, col, 16);
    else
    {
        if (g_cfg.glow) dl->AddCircle(head, headR + 1.5f, IM_COL32(0, 0, 0, 90), 16, th * 2.2f);
        dl->AddCircle(head, headR, col, 16, th);
    }
}

// Tesseliacao do anel: passo de ~6px de arco mantem a flecha (sagitta) abaixo de
// 0,04px em qualquer raio. Com 32 lados fixos o raio grande virava poligono.
static int RingSegs(float r)
{
    int s = (int)(r * 1.05f);
    if (s < 48) s = 48;
    if (s > 256) s = 256;
    return s;
}

static inline ImU32 DimAlpha(ImU32 col, float k)
{
    const ImU32 a = (col >> 24) & 0xFFu;
    return (col & 0x00FFFFFFu) | ((ImU32)(int)(a * k + .5f) << 24);
}

// Anel sem serrilhado na MESMA espessura: e a pena empilhada ja aceita nas linhas
// do ESP (rage/src/drawing/drawing.cpp:84) aplicada a circulo — o nucleo fica com o
// alfa e a largura que o usuario escolheu, e duas passadas concentricas mais largas
// (0,45 e 0,16 do alfa) fazem a queda de borda que o flip model nao tem (sem MSAA).
// Sem as penumbras o traco de 1px serra em cada oitavo; com elas ele continua 1px solido.
static void AaRing(ImDrawList* dl, ImVec2 c, float r, ImU32 col, float th)
{
    if (r < 1.f) return;
    const int seg = RingSegs(r);
    dl->AddCircle(c, r, DimAlpha(col, .16f), seg, th + 2.2f);
    dl->AddCircle(c, r, DimAlpha(col, .45f), seg, th + 1.1f);
    dl->AddCircle(c, r, col, seg, th);
}

// ---------------------------------------------------------------------------
// prints de debug do ESP — conta, por janela de 4 s, ONDE cada jogador foi
// descartado. Sem isto "o box nao aparece" e indistinguivel de "o ESP nao tem
// jogador", de "a camera esta morta" e de "o estilo do box esta NONE".
// ---------------------------------------------------------------------------
enum {
    kWCam = 0,   // snapshot sem camera
    kWOff,       // espEnabled desligado
    kWPos,       // posOk falso (sem raiz/posicao)
    kWDist,      // alem de maxDist
    kWEnemy,     // filtro "so inimigos"
    kWVis,       // filtro "so visiveis"
    kWDead,      // morto escondido
    kWSelf,      // self escondido
    kWMate,      // teammate escondido
    kWDrawn,     // chegou ao DrawPlayer
    kWNoW2S,     // projeto de pe/cabeca falhou (camera ruim / atras)
    kWThin,      // altura < 3px (projecao degenerada)
    kWBoxOff,    // desenhado mas boxCorner=boxFull=0 -> ESTILO NONE
    kWBox,       // box desenhado
    kWCount
};
static int g_why[kWCount] = {};
static DWORD g_whyT = 0;

static void WhyFlush()
{
    const DWORD now = GetTickCount();
    if (now - g_whyT < 4000) return;
    g_whyT = now;
    if (!g_why[kWDrawn] && !g_why[kWCam] && !g_why[kWPos] && !g_why[kWVis] &&
        !g_why[kWEnemy] && !g_why[kWNoW2S] && !g_why[kWBoxOff]) return;
    L("esp/box: semCam=%d espOff=%d semPos=%d dist=%d inim=%d visivel=%d morto=%d self=%d mate=%d "
      "| desenhados=%d semW2S=%d finos=%d boxOFF=%d boxOK=%d | cfg box=%d/%d\n",
      g_why[kWCam], g_why[kWOff], g_why[kWPos], g_why[kWDist], g_why[kWEnemy], g_why[kWVis],
      g_why[kWDead], g_why[kWSelf], g_why[kWMate], g_why[kWDrawn], g_why[kWNoW2S], g_why[kWThin],
      g_why[kWBoxOff], g_why[kWBox], (int)g_cfg.boxCorner, (int)g_cfg.boxFull);
    memset(g_why, 0, sizeof(g_why));
}

static void DrawPlayer(ImDrawList* dl, const Cam& cam, const Player& p, int w, int h)
{
    ImU32 col = !p.alive ? Col(g_colDead)
                    : p.self ? Col(g_colSelf)
                    : (p.enemy ? Col(g_colEnemy) : Col(g_colMate));
    // brightness multiplicador (premia look)
    if (g_cfg.brightness != 1.f)
    {
        const ImU32 r = ((col >> 16) & 0xFF), g = ((col >> 8) & 0xFF), b = (col & 0xFF), a = (col >> 24) & 0xFF;
        auto sc = [&](ImU32 ch) { const int v = (int)(ch * g_cfg.brightness); return (ImU32)(v > 255 ? 255 : v); };
        col = (a << 24) | (sc(r) << 16) | (sc(g) << 8) | sc(b);
    }
    // se nao for visivel, aplicar cor "fantasma" depois da brightness
    if (!p.vis && p.enemy)
    {
        // cor laranja "fantasma" para oponentes sem visao geometrica
        col = IM_COL32(255, 165, 0, 180);
    }
    const float th = g_cfg.thickness;

    // bounds: usa ossos REAIS quando disponiveis (alinhamento perfeito)
    // senao cai no fallback centralizado no RootComponent (CapsuleComponent fica no centro do corpo)
    Vec3 feetPos{ p.pos.x, p.pos.y, p.pos.z - g_cfg.height * 0.5f };
    Vec3 headPos{ p.pos.x, p.pos.y, p.pos.z + g_cfg.height * 0.5f };
    if (p.bones.size() >= 2)
    {
        // encontra Z min (pes) e Z max (cabeca) entre os ossos validos
        double zMin = 1e30, zMax = -1e30;
        double cx = 0, cy = 0;
        int cnt = 0;
        for (const auto& b : p.bones)
        {
            if (b.z < zMin) zMin = b.z;
            if (b.z > zMax) zMax = b.z;
            cx += b.x; cy += b.y;
            ++cnt;
        }
        if (cnt > 0 && zMax > zMin)
        {
            feetPos = { cx / cnt, cy / cnt, zMin };
            headPos = { cx / cnt, cy / cnt, zMax + 4.f }; // +4cm margem acima da cabeca
        }
    }

    double dFeet = 0, dHead = 0;
    Vec2 sf{}, sh{};
    const bool okF = W2S(cam, w, h, feetPos, sf, dFeet);
    const bool okH = W2S(cam, w, h, headPos, sh, dHead);

    if (!okF || !okH)
    {
        // atras da camera: seta na borda (continua util)
        if (g_cfg.offscreen && dFeet <= 10.0)
        {
            const double tx = (p.pos.x - cam.loc.x) * cam.rx + (p.pos.y - cam.loc.y) * cam.ry +
                              (p.pos.z - cam.loc.z) * cam.rz;
            const double ty = (p.pos.x - cam.loc.x) * cam.ux + (p.pos.y - cam.loc.y) * cam.uy +
                              (p.pos.z - cam.loc.z) * cam.uz;
            double ang = atan2(-ty, tx);
            const float cx = w / 2.f, cy = h / 2.f;
            const float r = (float)std::min(w, h) * 0.42f;
            ImVec2 at{ cx + (float)cos(ang) * r, cy + (float)sin(ang) * r };
            dl->AddCircleFilled(at, 5.f, col);
            char d[24];
            snprintf(d, sizeof(d), "%.0fm", p.dist / 100.0);
            dl->AddText(ImVec2(at.x + 8, at.y - 7), col, d);
        }
        ++g_why[kWNoW2S];
        return;
    }

    float x1 = std::min(sh.x, sf.x), x2 = std::max(sh.x, sf.x);
    float y1 = std::min(sh.y, sf.y), y2 = std::max(sh.y, sf.y);
    // largura do corpo: proporcao da altura (evita caixa de largura fixa)
    const float bh = y2 - y1;
    if (bh < 3.f) { ++g_why[kWThin]; return; }
    const float bw = bh * 0.34f;
    const float cxm = (x1 + x2) * 0.5f;
    x1 = cxm - bw * 0.5f; x2 = cxm + bw * 0.5f;

    if (!g_cfg.boxFull && !g_cfg.boxCorner) ++g_why[kWBoxOff];
    else ++g_why[kWBox];

    if (g_cfg.boxFull)
    {
        dl->AddRectFilled(ImVec2(x1, y1), ImVec2(x2, y2), IM_COL32(0, 0, 0, 70));
        if (g_cfg.glow) dl->AddRect(ImVec2(x1, y1), ImVec2(x2, y2), IM_COL32(0, 0, 0, 90), 0.f, 0, th * 3.f);
        dl->AddRect(ImVec2(x1, y1), ImVec2(x2, y2), col, 0.f, 0, th);
    }

    // chams: preenche a silhueta 3D (ossos + cabeca + tronco) com cor fullbright translucida
    if (g_cfg.chams && p.alive)
    {
        const ImU32 fill = (col & 0x00FFFFFFu) | ((ImU32)(int)g_cfg.chamsAlpha << 24);
        const ImU32 glowFill = (col & 0x00FFFFFFu) | ((ImU32)std::max(18, (int)(g_cfg.chamsAlpha * 0.45f)) << 24);
        bool drewBones = false;
        if (p.bones.size() >= 6 && p.bonePar.size() == p.bones.size())
        {
            std::vector<ImVec2> bsc(p.bones.size());
            std::vector<char> bok(p.bones.size(), 0);
            int validCnt = 0;
            for (size_t i = 0; i < p.bones.size(); ++i)
            {
                Vec2 bs{}; double dep = 0;
                if (W2S(cam, w, h, p.bones[i], bs, dep)) { bsc[i] = ImVec2(bs.x, bs.y); bok[i] = 1; ++validCnt; }
            }
            if (validCnt >= 4)
            {
                drewBones = true;
                const float limbW = Clampf(bh * 0.085f, 5.f, 20.f);
                for (size_t i = 0; i < p.bones.size(); ++i)
                {
                    if (!bok[i]) continue;
                    const int par = p.bonePar[i];
                    if (par >= 0 && (size_t)par < p.bones.size() && bok[par])
                    {
                        const float dx = bsc[i].x - bsc[par].x, dy = bsc[i].y - bsc[par].y;
                        const float d2 = dx * dx + dy * dy;
                        if (d2 > 1.f && d2 < bh * bh * 0.65f)
                        {
                            dl->AddLine(bsc[par], bsc[i], glowFill, limbW * 1.45f);
                            dl->AddLine(bsc[par], bsc[i], fill, limbW);
                        }
                    }
                }
                if (p.headBone >= 0 && (size_t)p.headBone < p.bones.size() && bok[p.headBone])
                {
                    const float hr = Clampf(bh * 0.09f, 4.f, 22.f);
                    dl->AddCircleFilled(bsc[p.headBone], hr * 1.25f, glowFill, 16);
                    dl->AddCircleFilled(bsc[p.headBone], hr, fill, 16);
                }
            }
        }
        if (!drewBones)
        {
            // sem ossos: silhueta proporcional (stick figure) em vez do
            // retangulo opaco — o "blob branco" que parecia osso quebrado
            const float limbW = Clampf(bh * 0.10f, 5.f, 22.f);
            ProcSkeleton(dl, x1, y1, x2, y2, fill, th, true, limbW);
        }
    }

    if (g_cfg.boxCorner)
    {
        const float len = bh * 0.22f;
        if (g_cfg.glow)
        {
            const ImU32 g = IM_COL32(0, 0, 0, 90);
            dl->AddLine(ImVec2(x1, y1), ImVec2(x1 + len, y1), g, th * 3.f);
            dl->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 + len), g, th * 3.f);
            dl->AddLine(ImVec2(x2, y1), ImVec2(x2 - len, y1), g, th * 3.f);
            dl->AddLine(ImVec2(x2, y1), ImVec2(x2, y1 + len), g, th * 3.f);
            dl->AddLine(ImVec2(x1, y2), ImVec2(x1 + len, y2), g, th * 3.f);
            dl->AddLine(ImVec2(x1, y2), ImVec2(x1, y2 - len), g, th * 3.f);
            dl->AddLine(ImVec2(x2, y2), ImVec2(x2 - len, y2), g, th * 3.f);
            dl->AddLine(ImVec2(x2, y2), ImVec2(x2, y2 - len), g, th * 3.f);
        }
        GlowLine(dl, ImVec2(x1, y1), ImVec2(x1 + len, y1), col, th);
        GlowLine(dl, ImVec2(x1, y1), ImVec2(x1, y1 + len), col, th);
        GlowLine(dl, ImVec2(x2, y1), ImVec2(x2 - len, y1), col, th);
        GlowLine(dl, ImVec2(x2, y1), ImVec2(x2, y1 + len), col, th);
        GlowLine(dl, ImVec2(x1, y2), ImVec2(x1 + len, y2), col, th);
        GlowLine(dl, ImVec2(x1, y2), ImVec2(x1, y2 - len), col, th);
        GlowLine(dl, ImVec2(x2, y2), ImVec2(x2 - len, y2), col, th);
        GlowLine(dl, ImVec2(x2, y2), ImVec2(x2, y2 - len), col, th);
    }

    // hierarquia de ossos: usa bonePar quando disponivel (tamanho consistente)
    // senao cai em busca vizinho-proximo com limite boneMax e filtragem de boneCore.
    if (g_cfg.skeleton && !p.bones.empty())
    {
        std::vector<ImVec2> sc(p.bones.size());
        std::vector<char> ok(p.bones.size(), 0);
        for (size_t i = 0; i < p.bones.size(); ++i)
        {
            Vec2 s{}; double dep = 0;
            if (W2S(cam, w, h, p.bones[i], s, dep)) { sc[i] = ImVec2(s.x, s.y); ok[i] = 1; }
        }

        // determina quantos ossos desenhar (limite configuravel)
        const size_t nB = p.bones.size();
        const size_t wantMax = (size_t)(g_cfg.boneMax > 0 ? g_cfg.boneMax : 64);
        const size_t boneLimit = nB < wantMax ? nB : wantMax;

        // verifica se temos hierarquia consistente (bonePar pelo menos tantoquanto bones)
        const bool hasHierarchy = (p.bonePar.size() >= nB);

        const float dot = std::max(1.3f, th * 0.9f);

        if (hasHierarchy)
        {
            // desenha conexoes pais-filho usando a hierarquia real
            for (size_t i = 1; i < boneLimit; ++i)
            {
                if (!ok[i]) continue;
                // filtra ossos nao-core quando temos filtragem disponivel
                if (p.boneCore.size() > i && !p.boneCore[i]) continue;
                int32_t pa = p.bonePar[i];
                // sobe na hierarquia at most 4 levels pulando helpers/trewist
                if (pa >= 0 && (size_t)pa < ok.size())
                {
                    int hops = 0;
                    while (pa > 0 && hops < 4)
                    {
                        if (!p.boneCore.size() || p.boneCore[(size_t)pa]) break;
                        pa = p.bonePar[(size_t)pa];
                        ++hops;
                    }
                }
                // liga se pai valido e visivel, e o proprio filho e core (ou nao ha filtragem)
                if (pa >= 0 && (size_t)pa < (int)ok.size() && ok[(size_t)pa] &&
                    (p.boneCore.size() < nB || !p.boneCore[i] || p.boneCore[(size_t)pa]))
                {
                    const double wx = p.bones[i].x - p.bones[(size_t)pa].x;
                    const double wy = p.bones[i].y - p.bones[(size_t)pa].y;
                    const double wz = p.bones[i].z - p.bones[(size_t)pa].z;
                    const double d3 = wx * wx + wy * wy + wz * wz;
                    if (d3 < 1.0 || d3 > 110.0 * 110.0) continue;
                    const float dx = sc[i].x - sc[(size_t)pa].x, dy = sc[i].y - sc[(size_t)pa].y;
                    const float d2 = dx * dx + dy * dy;
                    if (d2 > 1.f && d2 < bh * bh * 0.65f)
                        GlowLine(dl, sc[i], sc[(size_t)pa], col, th);
                }
            }
            // desenha a raiz como ponto
            if (ok[0] && (p.boneCore.size() < nB || p.boneCore[0]))
                dl->AddCircleFilled(sc[0], dot, col);
        }
        else
        {
            // sem hierarquia consistente: conecta cada osso ao vizinho mais proximo
            // entre os anteriores, com limite de distancia 50cm e limite boneMax
            for (size_t i = 1; i < boneLimit; ++i)
            {
                if (!ok[i]) continue;
                if (p.boneCore.size() > i && !p.boneCore[i]) continue;
                // procura o vizinho mais proximo entre os anteriores (j < i)
                size_t best = (size_t)-1;
                float bestD = 50.f * 50.f;  // 50cm max
                for (size_t j = 0; j < i; ++j)
                {
                    if (!ok[j]) continue;
                    if (p.boneCore.size() > j && !p.boneCore[j]) continue;
                    const double dx = p.bones[i].x - p.bones[j].x;
                    const double dy = p.bones[i].y - p.bones[j].y;
                    const double dz = p.bones[i].z - p.bones[j].z;
                    const float d2 = (float)(dx * dx + dy * dy + dz * dz);
                    if (d2 < bestD) { bestD = d2; best = j; }
                }
                if (best != (size_t)-1 && ok[best] &&
                    (p.boneCore.size() < nB || p.boneCore[best] || p.boneCore[i]))
                {
                    GlowLine(dl, sc[i], sc[best], col, th);
                }
                else
                {
                    dl->AddCircleFilled(sc[i], dot, col);
                }
            }
            // desenha a raiz como ponto
            if (ok[0] && (p.boneCore.size() < nB || p.boneCore[0]))
                dl->AddCircleFilled(sc[0], dot, col);
        }
    }
    else if (g_cfg.skeleton)
    {
        // sem ossos reais (mesh culado / CST vazio): stick-figure proporcional
        // para TODO personagem ter esqueleto — sem isto 4 de 17 ficavam so com caixa
        ProcSkeleton(dl, x1, y1, x2, y2, col, th, false, th);
    }

    if (g_cfg.headDot)
    {
        const float r = std::max(2.5f, bh * 0.055f);
        ImVec2 c{ (x1 + x2) * 0.5f, y1 + r };
        if (p.headBone >= 0 && (size_t)p.headBone < p.bones.size())
        {
            Vec2 hs{}; double hdep = 0;
            if (W2S(cam, w, h, p.bones[(size_t)p.headBone], hs, hdep))
                c = ImVec2(hs.x, hs.y);
        }
        if (g_cfg.glow) dl->AddCircle(c, r + 2.f, IM_COL32(0, 0, 0, 90), 12, th * 2.4f);
        dl->AddCircle(c, r, col, 14, th);
    }

    if (g_cfg.snap)
    {
        const float ax = g_cfg.snapFrom == 0 ? 0.f : (g_cfg.snapFrom == 1 ? w * 0.5f : (float)w);
        const float ay = g_cfg.snapTo == 0 ? 0.f : (g_cfg.snapTo == 1 ? (float)h : h * 0.5f);
        GlowLine(dl, ImVec2(ax, ay), ImVec2((x1 + x2) * 0.5f, (y1 + y2) * 0.5f), col, 1.f);
    }

    // health bar lateral esquerda
    if (g_cfg.healthBar && p.hp >= 0.f && p.hpMax > 0.f)
    {
        const float frac = Clampf(p.hp / p.hpMax, 0.f, 1.f);
        const float barW = 4.f * g_cfg.hudScale;
        const float barX = x1 - barW - 3.f;
        dl->AddRectFilled(ImVec2(barX - 1, y1 - 1), ImVec2(barX + barW + 1, y2 + 1), IM_COL32(0, 0, 0, 160));
        ImU32 hpc;
        if (frac > 0.55f)      hpc = IM_COL32(46, 204, 113, 255);
        else if (frac > 0.25f) hpc = IM_COL32(241, 196, 15, 255);
        else                   hpc = IM_COL32(231, 76, 60, 255);
        const float fillH = (y2 - y1) * frac;
        dl->AddRectFilled(ImVec2(barX, y2 - fillH), ImVec2(barX + barW, y2), hpc);
        if (g_cfg.glow) dl->AddRect(ImVec2(barX - 1, y1 - 1), ImVec2(barX + barW + 1, y2 + 1), IM_COL32(0, 0, 0, 90), 0.f, 0, 1.f);
    }

    // texto: nome em cima, distancia embaixo, ambos com bastidor preto
    auto outlined = [&](ImVec2 at, const char* txt, ImU32 c, float scale) {
        const ImVec4 sh{ 0.f, 0.f, 0.f, 0.85f };
        const float oldScale = ImGui::GetIO().FontGlobalScale;
        ImGui::GetIO().FontGlobalScale = scale;
        for (int i = -1; i <= 1; ++i)
            for (int j = -1; j <= 1; ++j)
                if (i || j) dl->AddText(ImVec2(at.x + i, at.y + j), Col(sh), txt);
        dl->AddText(at, c, txt);
        ImGui::GetIO().FontGlobalScale = oldScale;
    };

    const char* who = p.name[0] ? p.name : (p.heroName.empty() ? nullptr : p.heroName.c_str());
    if (g_cfg.name && who)
    {
        // APENAS o nome do player — o resto (heroi/distancia) e opcao separada
        char txt[96];
        if (g_cfg.heroTag && !p.heroName.empty() && p.heroName != who)
            snprintf(txt, sizeof(txt), "%s | %s", who, p.heroName.c_str());
        else
            snprintf(txt, sizeof(txt), "%s", who);
        const ImVec2 ts = ImGui::CalcTextSize(txt);
        outlined(ImVec2((x1 + x2) * 0.5f - ts.x * 0.5f, y1 - ts.y - 4.f), txt, col, g_cfg.hudScale);
    }
    if (g_cfg.dist)
    {
        char txt[24];
        snprintf(txt, sizeof(txt), "%.0fm", p.dist / 100.0);
        const ImVec2 ts = ImGui::CalcTextSize(txt);
        outlined(ImVec2((x1 + x2) * 0.5f - ts.x * 0.5f, y2 + 2.f), txt, IM_COL32(235, 235, 245, 235), g_cfg.hudScale);
    }
    // estado de vida: numero ao lado da barra (premium health state)
    if (g_cfg.healthText && p.hp >= 0.f && p.hpMax > 0.f)
    {
        char txt[32];
        snprintf(txt, sizeof(txt), "%.0f", p.hp);
        outlined(ImVec2(x1 - 12.f, (y1 + y2) * 0.5f - 6.f), txt, IM_COL32(235, 235, 245, 235), g_cfg.hudScale * 0.9f);
    }

    // ---- stats do PlayerState (linhas opcionais empilhadas abaixo da caixa) ----
    if (p.statsOk)
    {
        const bool pediuAlgo = g_cfg.statsKD || g_cfg.statsAssist || g_cfg.statsStreak || g_cfg.statsScore
            || g_cfg.statsRank || g_cfg.statsDamage || g_cfg.statsHeal || g_cfg.statsHeroDamage
            || g_cfg.statsHitRate || g_cfg.statsLastBlow || g_cfg.statsSkin || g_cfg.statsShowHero
            || g_cfg.statsHeroUid || g_cfg.statsLiving || g_cfg.statsOnline || g_cfg.statsPick
            || g_cfg.statsRespawn || g_cfg.statsBot || g_cfg.statsTrain || g_cfg.statsBattle
            || g_cfg.statsSpectated || g_cfg.statsPtrs;
        if (pediuAlgo)
        {
            const ImU32 scol = IM_COL32(205, 210, 226, 235);
            float ly = y2 + 2.f;
            if (g_cfg.dist) ly += 15.f * g_cfg.hudScale;  // nao pisa na linha da distancia
            char t[96];
            auto linha = [&](const char* txt) {
                const ImVec2 ts = ImGui::CalcTextSize(txt);
                outlined(ImVec2((x1 + x2) * 0.5f - ts.x * 0.5f, ly), txt, scol, g_cfg.hudScale * 0.9f);
                ly += 14.f * g_cfg.hudScale;
            };
            if (g_cfg.statsKD && p.kills >= 0 && p.deaths >= 0) { snprintf(t, sizeof t, "K %d  D %d", p.kills, p.deaths); linha(t); }
            if (g_cfg.statsAssist && p.assists >= 0) { snprintf(t, sizeof t, "A %d", p.assists); linha(t); }
            if (g_cfg.statsStreak && p.streak >= 0) { snprintf(t, sizeof t, "Streak %d", p.streak); linha(t); }
            if (g_cfg.statsScore && p.score >= 0) { snprintf(t, sizeof t, "Score %d", p.score); linha(t); }
            if (g_cfg.statsRank && p.rank >= 0) { snprintf(t, sizeof t, "Rank %d", p.rank); linha(t); }
            if (g_cfg.statsDamage && p.dmg >= 0.f) { snprintf(t, sizeof t, "DMG %.0f", p.dmg); linha(t); }
            if (g_cfg.statsHeal && p.heal >= 0.f) { snprintf(t, sizeof t, "HEAL %.0f", p.heal); linha(t); }
            if (g_cfg.statsHeroDamage && p.heroDmg >= 0.f) { snprintf(t, sizeof t, "HERO DMG %.0f", p.heroDmg); linha(t); }
            if (g_cfg.statsHitRate && p.hitRate >= 0.f) { snprintf(t, sizeof t, "ACC %.2f", p.hitRate); linha(t); }
            if (g_cfg.statsLastBlow && p.lastBlow >= 0) { snprintf(t, sizeof t, "LAST %d", p.lastBlow); linha(t); }
            if (g_cfg.statsSkin && p.sculptId >= 0) { snprintf(t, sizeof t, "Skin %d", p.sculptId); linha(t); }
            if (g_cfg.statsShowHero && p.showHeroId >= 0) { snprintf(t, sizeof t, "HERO %d", p.showHeroId); linha(t); }
            if (g_cfg.statsHeroUid && p.selHeroUid >= 0) { snprintf(t, sizeof t, "HERO UID %d", p.selHeroUid); linha(t); }
            if (g_cfg.statsLiving && p.living >= 0) { snprintf(t, sizeof t, "STATE %d", p.living); linha(t); }
            if (g_cfg.statsOnline && p.online >= 0) { snprintf(t, sizeof t, "Status %d", p.online); linha(t); }
            if (g_cfg.statsPick && p.canPick >= 0) { snprintf(t, sizeof t, "Pick %d", p.canPick); linha(t); }
            if (g_cfg.statsRespawn) { snprintf(t, sizeof t, "Respawn %lld", p.respawnTime); linha(t); }
            if (g_cfg.statsBot && p.aiDiff >= 0) { snprintf(t, sizeof t, "Bot %d", p.aiDiff); linha(t); }
            if (g_cfg.statsTrain && p.isTrain >= 0) { snprintf(t, sizeof t, "TRAIN %d", p.isTrain); linha(t); }
            if (g_cfg.statsBattle && p.battleUid >= 0) { snprintf(t, sizeof t, "BATTLE %d", p.battleUid); linha(t); }
            if (g_cfg.statsSpectated && p.beSpectated >= 0) { snprintf(t, sizeof t, "SPECT %d", p.beSpectated); linha(t); }
            if (g_cfg.statsPtrs && (p.pGameState || p.pGameMode))
            {
                snprintf(t, sizeof t, "GS %llX GM %llX", (unsigned long long)p.pGameState, (unsigned long long)p.pGameMode);
                linha(t);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// keybinds: nome de tecla, modificadores, modo de ativacao e captura sem
// bloqueio moram em ui_rivals.hpp (hooks de sistema globais + polling).
// As portas continuas (aim/trig) sao perguntadas por essas assinaturas.
// ---------------------------------------------------------------------------
namespace ui { static bool AimGate(); static bool TrigGate(); }
static bool AimGateForBot() { return ui::AimGate(); }

// tiro via driver (mouclass) — DOWN/UP SEMPRE pareados. Um UP perdido deixa o
// botao preso no jogo e o proximo clique fisico chega sem borda (tiro morto).
static void TrigClick()
{
    if (!mrv::comm::mouse_click(0x0001)) return;   // DOWN recusado: nao deixa meio
    if (!mrv::comm::mouse_click(0x0002)) mrv::comm::mouse_click(0x0002);  // refaz UP
}

// triggerbot: dispara via driver (CMD_MOUSE_CLICK) quando o crosshair cobre
// um inimigo. Geometria barata: projeta cabeca/pes de cada inimigo e testa se
// o centro da tela cai no segmento vertical + tolerancia horizontal.
static void RunTrigger(const Snapshot& s)
{
    if (!g_cfg.trigEnabled || !s.camOk) return;
    if (!ui::TrigGate()) return;

    // LMB FISICO em baixo = o tiro ja esta saindo. Injetar DOWN/UP agora so
    // desestabiliza: o UP artificial corta o tiro SEGURADO e o clique seguinte
    // chega sem borda — era o "as vezes o botao de atirar nao funciona".
    if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) return;

    Cam cam{ s.cam, s.camRot, s.fov };
    CamPrepare(cam, g_w, g_h);
    const float cx = g_w * 0.5f, cy = g_h * 0.5f;
    float bestScore = 1e9f;
    bool any = false;
    for (const auto& p : s.players)
    {
        if (!p.posOk || p.self || !p.alive) continue;
        if (g_cfg.aimEnemiesOnly && !p.enemy) continue;
        Vec3 headPos{ p.pos.x, p.pos.y, p.pos.z + g_cfg.height * 0.92f };
        if (!p.bones.empty()) headPos = p.bones[0];
        Vec3 feetPos = p.pos;
        double dH = 0, dF = 0;
        Vec2 sh{}, sf{};
        if (!W2S(cam, g_w, g_h, headPos, sh, dH)) continue;
        if (!W2S(cam, g_w, g_h, feetPos, sf, dF)) continue;
        if (dH < 50.0) continue;
        const float yTop = std::min(sh.y, sf.y), yBot = std::max(sh.y, sf.y);
        if (cy < yTop - 4.f || cy > yBot + 4.f) continue;
        const float halfW = std::max(8.f, (yBot - yTop) * 0.30f);
        const float dx = std::fabs(cx - sh.x);
        if (dx > halfW) continue;
        const float score = dx + std::fabs(cy - sh.y) * 0.2f;
        if (score < bestScore) { bestScore = score; any = true; }
    }
    if (!any) return;

    static ULONGLONG s_lastShot = 0;
    const ULONGLONG now = GetTickCount64();
    // cadencia: rapid fire zera o delay (clica no maximo a cada 45ms);
    // sem rapid respeita o trigDelay do usuario.
    const ULONGLONG minGap = g_cfg.rapidFire ? 45ULL : (ULONGLONG)g_cfg.trigDelay;
    if (now - s_lastShot < minGap) return;

    s_lastShot = now;
    TrigClick();
}

// helpers de selecao de osso: priorizam o headBone do jogo, depois fallback por Z
size_t pickBoneHead(const Player& p, float minZ, float spanZ, size_t boneCount)
{
    // PRIORIDADE 1: headBone semanticamente definido pelo jogo
    if (p.headBone >= 0 && (size_t)p.headBone < boneCount) return (size_t)p.headBone;
    // PRIORIDADE 2: bone mais proximo do Z da cabeca (minZ + 88% do span)
    float targetZ = minZ + spanZ * 0.88f;
    size_t bestIdx = 0;
    float bestD = 1e9f;
    for (size_t bi = 0; bi < boneCount; ++bi)
    {
        float d = fabsf((float)p.bones[bi].z - targetZ);
        if (d < bestD) { bestD = d; bestIdx = bi; }
    }
    return bestIdx;
}

size_t pickBoneZTarget(const Player& p, float targetZ, size_t excludeIdx, size_t boneCount)
{
    size_t bestIdx = (excludeIdx == (size_t)-1 || excludeIdx >= boneCount) ? 0 : excludeIdx;
    float bestD = 1e9f;
    for (size_t bi = 0; bi < boneCount; ++bi)
    {
        if ((int)bi == (int)excludeIdx) continue;
        float d = fabsf((float)p.bones[bi].z - targetZ);
        if (d < bestD) { bestD = d; bestIdx = bi; }
    }
    return bestIdx;
}

// encaminha o snapshot para o aimbot (módulo separado em aimbot.cpp)
static void RunAimbot(const Snapshot& s)
{
    if (!g_cfg.aimEnabled || !s.camOk)
    {
        aimbot::reset();
        return;
    }

    aimbot::set_config(g_cfg.aimEnabled, g_cfg.aimBone,
                       g_cfg.aimSmooth, g_cfg.aimFov, g_cfg.aimDist,
                       g_cfg.height, g_cfg.aimEnemiesOnly, g_cfg.aimVisCheck,
                       g_cfg.aimPredict, g_cfg.aimPredMul);

    static std::vector<AimPlayer> aps;
    aps.clear();
    aps.reserve(s.players.size());
    for (const auto& p : s.players)
    {
        AimPlayer a{};
        a.ps = p.ps;
        a.wx = (float)p.pos.x; a.wy = (float)p.pos.y; a.wz = (float)p.pos.z;
        a.posOk = p.posOk; a.self = p.self; a.enemy = p.enemy;
        a.alive = p.alive; a.dist = p.dist;
        a.vis = p.vis;
        a.vx = p.vx; a.vy = p.vy; a.vz = p.vz; a.hasVel = p.hasVel;
        a.hasBones = false;
        if (p.bones.size() >= 1)
        {
            float minZ = 1e9f, maxZ = -1e9f;
            for (size_t bi = 0; bi < p.bones.size(); ++bi)
            {
                const float bz = (float)p.bones[bi].z;
                if (bz < minZ) minZ = bz;
                if (bz > maxZ) maxZ = bz;
            }
            const float spanZ = (maxZ > minZ + 10.f) ? (maxZ - minZ) : g_cfg.height;

            size_t headIdx = (p.headBone >= 0 && p.headBone < (int)p.bones.size()) ? (size_t)p.headBone : pickBoneHead(p, minZ, spanZ, p.bones.size());
            a.headX = (float)p.bones[headIdx].x;
            a.headY = (float)p.bones[headIdx].y;
            a.headZ = (float)p.bones[headIdx].z;

            // chest: usa chestBone se valido, senao busca proximo por Z
            size_t chestIdx = (p.chestBone >= 0 && p.chestBone < (int)p.bones.size()) ? (size_t)p.chestBone : pickBoneZTarget(p, minZ + spanZ * 0.65f, headIdx, p.bones.size());
            a.chestX = (float)p.bones[chestIdx].x;
            a.chestY = (float)p.bones[chestIdx].y;
            a.chestZ = (float)p.bones[chestIdx].z;

            // hip: usa hipBone se valido, senao busca próximo por Z
            size_t hipIdx = (p.hipBone >= 0 && p.hipBone < (int)p.bones.size()) ? (size_t)p.hipBone : pickBoneZTarget(p, minZ + spanZ * 0.45f, chestIdx, p.bones.size());
            a.hipX = (float)p.bones[hipIdx].x;
            a.hipY = (float)p.bones[hipIdx].y;
            a.hipZ = (float)p.bones[hipIdx].z;
            a.hasBones = true;
        }
        aps.push_back(a);
    }

    aimbot::set_input(s.cam.x, s.cam.y, s.cam.z,
                      s.camRot.x, s.camRot.y, s.fov,
                      g_off.pc, g_off.ctrlRotOff,
                      s.pcm, g_w, g_h,
                      aps.data(), (int)aps.size());
    aimbot::tick();
}

static void DrawEsp(ImDrawList* dl, const Snapshot& s)
{
    WhyFlush();
    if (!s.camOk || g_w <= 0) { ++g_why[kWCam]; return; }
    if (!g_cfg.espEnabled) { ++g_why[kWOff]; return; }
    Cam cam{ s.cam, s.camRot, s.fov };
    CamPrepare(cam, g_w, g_h);

    for (const auto& p : s.players)
    {
        if (!p.posOk) { ++g_why[kWPos]; continue; }
        if (p.dist > g_cfg.maxDist) { ++g_why[kWDist]; continue; }
        if (g_cfg.onlyEnemiesEsp && (p.self || !p.enemy)) { ++g_why[kWEnemy]; continue; }
        if (g_cfg.onlyVisible && !p.vis) { ++g_why[kWVis]; continue; }
        if (g_cfg.hideDead && !p.alive) { ++g_why[kWDead]; continue; }
        if (!g_cfg.showSelf && p.self) { ++g_why[kWSelf]; continue; }
        if (!g_cfg.showTeammate && !p.enemy && !p.self) { ++g_why[kWMate]; continue; }
        ++g_why[kWDrawn];
        DrawPlayer(dl, cam, p, g_w, g_h);
    }

    // radar/minimap: 150x150 no canto inferior direito
    if (g_cfg.radarEnabled)
    {
        const float radarW = 150.f;
        const float radarH = 150.f;
        const float margin = 10.f;
        const float rx = g_w - margin - radarW;
        const float ry = g_h - margin - radarH;

        // fundo da radar
        ImVec2 rmin{ rx, ry };
        ImVec2 rmax{ rx + radarW, ry + radarH };
        dl->AddRectFilled(rmin, rmax, IM_COL32(20, 20, 20, 200));
        dl->AddRect(rmin, rmax, IM_COL32(100, 100, 100, 255), 1.f);

        // circulo de fronteira do mundo (mapa completo)
        const float worldR = (radarW / 2.f) * 0.85f;
        dl->AddCircle(ImVec2(rx + radarW / 2.f, ry + radarH / 2.f), worldR, IM_COL32(80, 80, 80, 200), 32, 1.f);

        // desenhar jogadores na radar
        for (const auto& p : s.players)
        {
            if (!p.posOk || p.dist > g_cfg.maxDist) continue;
            if (g_cfg.onlyEnemiesEsp && (p.self || !p.enemy)) continue;
            if (g_cfg.onlyVisible && !p.vis) continue;
            if (g_cfg.hideDead && !p.alive) continue;
            if (!g_cfg.showSelf && p.self) continue;
            if (!g_cfg.showTeammate && !p.enemy && !p.self) continue;

            // projectar posicao para tela
            Vec3 feetPos{ p.pos.x, p.pos.y, p.pos.z - g_cfg.height * 0.5f };
            Vec2 ss{}; double dep = 0;
            if (!W2S(cam, g_w, g_h, feetPos, ss, dep)) continue;

            // mapear posicao da world para a radar
            // converte coordenadas de tela (0 a g_w, 0 a g_h) para coordenadas de radar
            float rxNorm = (ss.x / g_w) * 2.f - 1.f;  // -1 a 1
            float ryNorm = -(ss.y / g_h) * 2.f + 1.f; // -1 a 1 (inverter Y)

            // aplicar fator de distancia: jogadores proximos sao maiores
            float distFactor = 1.f - Clampf(p.dist / g_cfg.maxDist, 0.f, 1.f);
            float playerR = 3.f + distFactor * 5.f;  // de 3 a 8 pixels

            // posicao na radar
            float radarX = (rx + radarW / 2.f) + rxNorm * (radarW / 2.f - 8.f);
            float radarY = (ry + radarH / 2.f) + ryNorm * (radarH / 2.f - 8.f);

            // cor: inimigo vermelho, aliado verde/azul
            ImU32 col;
            if (p.enemy)
                col = IM_COL32(255, 50, 50, 255);  // vermelho
            else
                col = IM_COL32(50, 200, 255, 255); // azul claro para equipe

            // desenhar jogador na radar
            dl->AddCircleFilled(ImVec2(radarX, radarY), playerR, col, 12);

            // nome pequeno opcional
            char nameBuf[16];
            snprintf(nameBuf, sizeof(nameBuf), "%s", p.name);
            dl->AddText(ImVec2(radarX + playerR + 3, radarY - 5), col, nameBuf);
        }
    }

	// aim visual: mostra o alvo quando o aim esta ativo
    const float cx = g_w / 2.f, cy = g_h / 2.f;
    if (g_cfg.aimEnabled && aimbot::isActive())
    {
        AaRing(dl, ImVec2(cx, cy), g_cfg.aimFov, IM_COL32(255, 80, 80, 60), 1.f);
        float tsx, tsy;
        if (aimbot::getTargetScreen(tsx, tsy))
        {
            // verificar visibilidade do alvo travado
            bool isVisible = false;
            if (aimbot::s_lockPs != 0)
            {
                // tentar ler campo vis do AimPlayer - sera false se nao conseguirmos acessar
                isVisible = false;
            }

            // controlar pisca: lento fixo quando atraz de parede, piscar quando visivel
            static ULONGLONG lastBlinkT = 0;
            bool blinkOn = false;
            if (isVisible)
            {
                // alvo visivel: piscar a cada 200ms
                ULONGLONG now = GetTickCount64();
                if (now - lastBlinkT > 200) { blinkOn = !blinkOn; lastBlinkT = now; }
            }
            else
            {
                // alvo atraz de parede: fixo, nao piscar
                blinkOn = true;
            }

            int alpha = (int)(200.f * (blinkOn ? 1.f : 0.3f));
            dl->AddCircleFilled(ImVec2(tsx, tsy), 8.f, IM_COL32(255, 50, 50, alpha));
            dl->AddCircle(ImVec2(tsx, tsy), 12.f, IM_COL32(255, 50, 50, (int)(160.f * (blinkOn ? 1.f : 0.3f))), 16, 1.5f);

            // mostrar ID do jogador travado ao lado do alvo
            const char* tgtName = "<desconhecido>";
            char nameBuf[32] = {0};
            if (aimbot::s_lockPs != 0)
            {
                // tentar ler o nome do PlayerState usando o offset correto
                // PlayerNamePrivate layout em UE5: ponteiro em +0, ArrayNum em +8, ArrayMax em +0xC
                uint8_t raw[128] = {0};
                if (mrv::comm::read_buf(aimbot::s_lockPs + Off::PlayerNamePrivate, raw, sizeof(raw)))
                {
                    // ler ponteiro para dados do FString (em +0 do bloco lido, que e o offset PlayerNamePrivate)
                    uintptr_t namePtr = 0;
                    memcpy(&namePtr, raw, sizeof(namePtr));
                    // ler ArrayNum (em +8) e ArrayMax (em +0xC)
                    int32_t num = 0, maxL = 0;
                    memcpy(&num, raw + 8, 4);
                    memcpy(&maxL, raw + 0xC, 4);
                    // validar: num deve ser >= 1 e <= maxL-1, maxL razoavel
                    if (num >= 1 && num <= maxL - 1 && maxL > 0 && maxL <= 1024)
                    {
                        // ler caracteres do ponteiro alocado
                        wchar_t wbuf[33] = {};
                        const DWORD bytes = (DWORD)(std::min<int>(num, 31) * 2);
                        if (mrv::comm::read_buf(namePtr, wbuf, bytes))
                        {
                            // converter wchar->ASCII, validando intervalo imprimivel
                            int copied = 0;
                            for (int i = 0; i < num && i < 32 && i < (int)sizeof(nameBuf)-1; ++i)
                            {
                                if (wbuf[i] >= 32 && wbuf[i] <= 126) { nameBuf[copied++] = (char)wbuf[i]; }
                            }
                            nameBuf[copied] = 0;
                            if (nameBuf[0]) tgtName = nameBuf;
                            else tgtName = "<ID>";
                        }
                    }
                    else tgtName = "<ID>";
                }
                else tgtName = "<erro>";
            }

            // desenhar texto ao lado do alvo
            const float txtX = tsx + 16.f;
            const float txtY = tsy;
            const ImVec2 txtSize = ImGui::CalcTextSize(tgtName);
            dl->AddText(ImVec2(txtX, txtY), IM_COL32(255, 255, 255, 200), tgtName);
        }
    }

}

// ---- watermark -------------------------------------------------------------

// ---- watermark -------------------------------------------------------------
// Texto limpo no canto superior esquerdo: build + data da compilacao + estado
// vivo. Sem caixa pesada — so texto com sombra, legivel em qualquer mapa.
static void DrawWatermark(ImDrawList* dl, const Snapshot& s, float fps)
{
    static const char kBuild[] = __DATE__ " " __TIME__;   // data/hora do compile
    static ULONGLONG t0 = GetTickCount64();
    const ULONGLONG up = (GetTickCount64() - t0) / 1000ULL;
    char l1[160], l2[160], l3[160];
    snprintf(l1, sizeof l1, "MARVEL ESP  ·  build %s", kBuild);
    snprintf(l2, sizeof l2, "%s  ·  %.0f fps  ·  up %02llu:%02llu",
             s.inMatch ? "IN MATCH" : "MENU", fps, up / 60, up % 60);
    int vivos = 0, inim = 0;
    for (const auto& p : s.players) { if (p.posOk && p.alive) ++vivos; if (p.enemy && !p.self && p.alive) ++inim; }
    snprintf(l3, sizeof l3, "players %d  ·  enemies %d  ·  trig %s  aim %s",
             vivos, inim,
             (g_cfg.trigEnabled && ui::TrigGate()) ? "ON" : "--",
             (g_cfg.aimEnabled && ui::AimGate()) ? "ON" : "--");

    const float x = 14.f, y0 = 10.f, lh = 15.f * 1.0f;
    const ImU32 sh = IM_COL32(0, 0, 0, 200);
    const ImU32 c1 = IM_COL32(255, 90, 110, 235);   // destaque da marca
    const ImU32 c2 = IM_COL32(235, 235, 235, 210);
    const ImU32 c3 = IM_COL32(180, 180, 190, 190);
    dl->AddText(ImVec2(x + 1, y0 + 1), sh, l1);
    dl->AddText(ImVec2(x, y0), c1, l1);
    dl->AddText(ImVec2(x + 1, y0 + lh + 1), sh, l2);
    dl->AddText(ImVec2(x, y0 + lh), c2, l2);
    dl->AddText(ImVec2(x + 1, y0 + lh * 2 + 1), sh, l3);
    dl->AddText(ImVec2(x, y0 + lh * 2), c3, l3);
}

static void DrawHud(ImDrawList* dl, const Snapshot& s, float fps)
{
    if (!g_cfg.showHud || g_menuOpen) return;
    int enemies = 0, mates = 0, unknown = 0;
    for (const auto& p : s.players)
    {
        if (!p.posOk) { ++unknown; continue; }
        if (p.self) continue;
        if (p.enemy) ++enemies; else ++mates;
    }
    char txt[128];
    snprintf(txt, sizeof(txt), "MARVEL ESP  |  %s  |  %.0f fps  |  enemies %d  allies %d",
             s.inMatch ? "IN MATCH" : "menu", fps, enemies, mates);
    dl->AddText(ImVec2(14, 12), IM_COL32(255, 255, 255, 200), txt);
    if (!s.camOk)
        dl->AddText(ImVec2(14, 30), IM_COL32(255, 200, 90, 220), "camera unavailable - waiting for a live player");
}

// ---------------------------------------------------------------------------
// menu + keybinds: pele, widgets e a engine de atalhos vivem em
// ui_rivals.hpp. Header-only e incluido aqui (depois de Snapshot/offsets/paleta)
// e antes do loop, de modo que veja g_cfg, g_off, g_snap, SaveCfg e o swapchain.
// ---------------------------------------------------------------------------
// adiantamos so a assinatura: o cartao de status mostra a integridade do processo,
// e a medicao vive mais abaixo, junto do relance pelo UAC.
static DWORD IntegrityHere();
static const wchar_t* IntegrityName(DWORD rid);
#include "ui_rivals.hpp"

// Sinal do menu do PROPRIO jogo. Em partida o jogo trava o clip no viewport;
// quando ELE abre o menu (ESC) solta o clip (medido: 376,152-1650,868 ->
// -1920,-89-1920,1080 = tela virtual inteira). Clip cobrindo a area virtual
// = mouse livre = o jogo quer a seta de volta.
static bool ClipReleased()
{
    RECT rc{};
    if (!GetClipCursor(&rc)) return false;
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return rc.left <= vx && rc.top <= vy &&
           rc.right >= vx + GetSystemMetrics(SM_CXVIRTUALSCREEN) &&
           rc.bottom >= vy + GetSystemMetrics(SM_CYVIRTUALSCREEN);
}

// ---------------------------------------------------------------------------
static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    // ── CLKFWD: com o menu fechado o overlay RECEBE o mouse (regiao cheia = somos
    // a janela de hit-test por cima do jogo) e REENTREGA tudo ao jogo via
    // PostMessageW. HTTRANSPARENT sozinho NAO atravessa nesta maquina (medido no
    // rage): era ele que matava o tiro com o menu fechado. Mesma receita do rage
    // (rage/src/render/render.cpp, overlay_wndproc).
    const bool wheelMsg = (m == WM_MOUSEWHEEL || m == WM_MOUSEHWHEEL);
    if (wheelMsg && IsWindow(g_gameHwnd))
    {
        if (!g_menuOpen || !ImGui::GetIO().WantCaptureMouse)
        {
            PostMessageW(g_gameHwnd, m, w, l);
            if (!g_menuOpen) return 0;
        }
    }

    const bool mouseMsg = m == WM_MOUSEMOVE || m == WM_LBUTTONDOWN || m == WM_LBUTTONUP ||
                          m == WM_RBUTTONDOWN || m == WM_RBUTTONUP ||
                          m == WM_MBUTTONDOWN || m == WM_MBUTTONUP;
    if (!g_menuOpen && mouseMsg && IsWindow(g_gameHwnd))
    {
        // lParam vem no cliente NOSSO; o jogo espera o cliente DELE. Passar por
        // screen cobre tambem o caso das janelas nao estarem alinhadas.
        POINT pt{ static_cast<LONG>(static_cast<short>(LOWORD(l))),
                  static_cast<LONG>(static_cast<short>(HIWORD(l))) };
        ClientToScreen(h, &pt);
        ScreenToClient(g_gameHwnd, &pt);
        PostMessageW(g_gameHwnd, m, w, MAKELPARAM(pt.x, pt.y));
        if (m != WM_MOUSEMOVE)
        {
            static long fwdN = 0;
            ++fwdN;
            if (fwdN <= 3 || fwdN % 200 == 0)
                L("clique: reentregue ao jogo #%ld alvo=0x%llX\n",
                  fwdN, (unsigned long long)(uintptr_t)g_gameHwnd);
            return 0;   // clique e do jogo, nao nosso
        }
        // WM_MOUSEMOVE segue o fluxo normal p/ o ImGui tambem receber a posicao.
    }

    if (ImGui_ImplWin32_WndProcHandler(h, m, w, l)) return TRUE;
    switch (m)
    {
    case WM_NCHITTEST:
        // A regiao manda: vazia = nem chegamos aqui. Cheia = somos a janela de
        // hit-test DE PROPOSITO — o clique chega no wndproc e o CLKFWD acima o
        // reentrega ao jogo (mensagens sinteticas continuam transparentes).
        if (l == -1) return HTTRANSPARENT;
        return HTCLIENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;   // clique nosso nunca ativa a janela
    case WM_PAINT:
        ValidateRect(h, nullptr);
        return 0;
    case WM_SETCURSOR:
        // Cursor: SO aqui, e conforme o estado (receita validada no rage).
        // Menu ABERTO: em partida esconde a seta do OS (o ponteiro do menu e o
        // do ImGui); no lobby devolve a seta do OS — e ela que "volta" ao fechar.
        // Menu FECHADO EM PARTIDA: mata a seta — o jogo escondeu o cursor, mas
        // nos somos a janela sob o mouse e o DefWindowProc traria a seta de
        // volta (era ela que "nao sumia" e atrapalhava o tiro). EXCECAO: quando
        // o PROPRIO jogo abre o menu DELE (ESC), ele solta o clip e precisa da
        // seta — sem isso o menu do jogo fica sem cursor nenhum (medido).
        // Menu fechado no LOBBY: seta sempre — o jogo precisa dela.
        {
            const bool inMatch = g_inMatch.load(std::memory_order_relaxed);
            const bool clipFree = ClipReleased();
            bool arrow = true;
            bool touch = false;
            if (g_menuOpen)   { arrow = !inMatch; touch = true; }
            else if (inMatch) { arrow = clipFree; touch = true; }
            // fechado no lobby: NAO tocamos — o cursor e do jogo (maozinha etc).
            if (touch) SetCursor(arrow ? LoadCursorW(nullptr, IDC_ARROW) : nullptr);
            const int st = arrow ? (inMatch ? 1 : 2) : 0;
            static int curSt = -1;
            if (st != curSt)
            {
                curSt = st;
                L("cursor: %s (partida=%d clip=%s)\n",
                  st == 0 ? "escondido" : st == 1 ? "seta (menu do jogo)"
                                                  : "seta (lobby)",
                  (int)inMatch, clipFree ? "solto" : "travado");
            }
        }
        return TRUE;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(h, m, w, l);
}

// ---------------------------------------------------------------------------
// preview / shot — bancada de design do menu
// Sem jogo, sem driver e sem mexer no mouse de ninguem: abre uma janela nossa,
// publica um Snapshot sintetico (jogadores ficticios com esqueleto) e salva PNG
// direto do backbuffer. `--preview` deixa o painel na tela; `--shot` fotografa
// todas as abas e sai sozinho (validacao deterministica do visual).
// ---------------------------------------------------------------------------
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>   // CommandLineToArgvW / LocalFree do ParseArgs
#pragma comment(lib, "gdiplus.lib")

static bool g_preview = false;
static int g_shotLeft = 0;
static int g_shotStage = 0;
static float g_clearCol[4] = { 0.f, 0.f, 0.f, 0.f };
static ULONG_PTR g_gdipToken = 0;

static void ParseArgs()
{
    int n = 0;
    LPWSTR* av = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; av && i < n; ++i)
    {
        if (!lstrcmpW(av[i], L"--preview")) g_preview = true;
        else if (!lstrcmpW(av[i], L"--shot")) { g_preview = true; g_shotLeft = 24; }
        else if (!lstrcmpW(av[i], L"--psdump")) g_psDump = true;
        else if (!lstrcmpW(av[i], L"--ascdiag")) g_ascDiag = true;
    }
    if (av) LocalFree(av);
}

// ---------------------------------------------------------------------------
// integridade do processo. NAO e um gate: medimos so para o cartao de status
// poder dizer por que o hook global esta (ou nao) enxergando as teclas. Um ESP
// Medium IL com o jogo High IL teria o WH_KEYBOARD_LL pulado pelo Windows, e o
// contrario funciona — por isso o numero aparece na tela em vez de virar regra.
// ---------------------------------------------------------------------------
static DWORD IntegrityRid(HANDLE hProc)
{
    HANDLE tok = nullptr;
    if (!OpenProcessToken(hProc, TOKEN_QUERY, &tok)) return 0;
    DWORD need = 0;
    GetTokenInformation(tok, TokenIntegrityLevel, nullptr, 0, &need);
    std::vector<BYTE> buf(need ? need : 1);
    DWORD rid = 0;
    if (GetTokenInformation(tok, TokenIntegrityLevel, buf.data(), need, &need))
    {
        const PSID sid = *reinterpret_cast<PSID*>(buf.data());   // TOKEN_MANDATORY_LABEL.Label
        rid = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    }
    CloseHandle(tok);
    return rid;
}

static DWORD IntegrityHere()
{
    HANDLE self = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentProcessId());
    const DWORD rid = self ? IntegrityRid(self) : 0;
    if (self) CloseHandle(self);
    return rid;
}

// Janela REAL do jogo: visivel e com client >= 200x200. O bootstrapper do
// lancador nao tem janela — e e isso que separa ele do jogo de verdade.
static HWND FindGameWindow(DWORD pid)
{
    if (!pid) return nullptr;
    struct GW { DWORD pid; HWND hw; } cc{ pid, nullptr };
    EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
        auto* c = (GW*)lp;
        DWORD p = 0; GetWindowThreadProcessId(hw, &p);
        if (p == c->pid && IsWindowVisible(hw))
        {
            RECT r{}; GetClientRect(hw, &r);
            if (r.right - r.left > 200 && r.bottom - r.top > 200) { c->hw = hw; return FALSE; }
        }
        return TRUE;
    }, (LPARAM)&cc);
    return cc.hw;
}

static const wchar_t* IntegrityName(DWORD rid)
{
    if (rid >= SECURITY_MANDATORY_HIGH_RID) return L"admin";
    if (rid >= SECURITY_MANDATORY_MEDIUM_RID) return L"normal";
    if (rid) return L"baixa";
    return L"desconhecida";
}

static void PreviewScene(Snapshot& s)
{
    s.inMatch = true;
    s.camOk = true;
    s.fov = 90.f;
    s.cam = Vec3{ 0.f, 0.f, 70.f };
    s.camRot = Vec3{ 0.f, 0.f, 0.f };
    s.pcm = 0x1F2E3D4C5B6AULL;
    s.psCount = 6;
    s.reads = 184320;
    s.fails = 96;
    s.cycleMs = 7.4;
    s.actorCount = 214;
    strcpy(s.stage, "reading PlayerArray");

    struct Fake
    {
        float x, y, z, hp, hpMax;
        bool enemy, alive, self;
        const char* name;
        const char* hero;
    };
    const Fake f[] = {
        { 1600.f, -260.f, 0.f, 78.f, 100.f, true,  true,  false, "Storm",      "Morgan" },
        { 2100.f,  140.f, 0.f, 100.f, 100.f, true,  true,  false, "Wolverine",  "Reece" },
        { 1350.f,  330.f, 0.f, 34.f, 100.f,  true,  true,  false, "Iron Man",   "Morder" },
        { 2600.f,  -60.f, 0.f, 55.f,  75.f,   false, true,  false, "Magneto",    "Sharon" },
        { 1900.f,  520.f, 0.f, 0.f,   100.f,  true,  false, false, "Psylocke",   "Ken" },
        { 1150.f,  -40.f, 0.f, 91.f, 100.f,  false, true,  true,  "voce",         "Pheara" },
    };
    for (const Fake& k : f)
    {
        Player p;
        p.pos = Vec3{ k.x, k.y, k.z };
        p.posOk = true;
        p.alive = k.alive;
        p.self = k.self;
        p.enemy = k.enemy;
        p.team = k.enemy ? 2 : 1;
        p.hp = k.hp;
        p.hpMax = k.hpMax;
        p.dist = k.x / 100.f;
        snprintf(p.name, sizeof p.name, "%s", k.name);
        p.hero = "42";
        p.heroName = k.hero;
        p.actor = 0x140000000ULL + (uintptr_t)p.dist;
        // esqueleto ficticio em coordenadas de mundo: quadril, peito, cabeca,
        // bracos e pernas — da linha de g_cfg.height e cai no chao.
        const float h = 175.f;
        const Vec3& o = p.pos;
        p.bones = {
            Vec3{ o.x, o.y, o.z + h * .52f },          // quadril
            Vec3{ o.x, o.y, o.z + h * .82f },          // peito
            Vec3{ o.x, o.y, o.z + h * .98f },          // cabeca
            Vec3{ o.x, o.y - 26.f, o.z + h * .78f },   // ombro E
            Vec3{ o.x + 30.f, o.y - 58.f, o.z + h * .45f }, // mao E
            Vec3{ o.x, o.y + 26.f, o.z + h * .78f },   // ombro D
            Vec3{ o.x + 30.f, o.y + 58.f, o.z + h * .45f }, // mao D
            Vec3{ o.x, o.y - 16.f, o.z },              // pe E
            Vec3{ o.x, o.y + 16.f, o.z },              // pe D
        };
        p.bonePar = { -1, 0, 1, 1, 3, 1, 5, 0, 0 };
        s.players.push_back(std::move(p));
    }
}

static bool PngEncoderClsid(CLSID* out)
{
    using namespace Gdiplus;
    UINT num = 0, size = 0;
    GetImageEncodersSize(&num, &size);
    if (!size) return false;
    ImageCodecInfo* info = (ImageCodecInfo*)malloc(size);
    if (!info) return false;
    bool ok = false;
    if (GetImageEncoders(num, size, info) == Ok)
        for (UINT i = 0; i < num; ++i)
            if (wcscmp(info[i].MimeType, L"image/png") == 0) { *out = info[i].Clsid; ok = true; break; }
    free(info);
    return ok;
}

static bool CapturePng(const wchar_t* path)
{
    if (!g_swap || !g_dev || !g_ctx) { L("shot: sem swapchain\n"); return false; }
    ID3D11Texture2D* back = nullptr;
    HRESULT hr = g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back);
    if (FAILED(hr) || !back) { L("shot: GetBuffer 0x%08X\n", (unsigned)hr); return false; }
    D3D11_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    D3D11_TEXTURE2D_DESC sd = d;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.MiscFlags = 0;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    ID3D11Texture2D* st = nullptr;
    hr = g_dev->CreateTexture2D(&sd, nullptr, &st);
    if (FAILED(hr) || !st) { L("shot: staging 0x%08X (%ux%u fmt %u misc 0x%X)\n", (unsigned)hr, d.Width, d.Height, (unsigned)d.Format, (unsigned)d.MiscFlags); back->Release(); return false; }
    // Copia ANTES do Present: no flip model o buffer entregue deixa de ser nosso,
    // entao a leitura tem acontecer com ele ainda em maos (receita provada no lab).
    g_ctx->CopyResource(st, back);
    back->Release();
    D3D11_MAPPED_SUBRESOURCE mp{};
    bool ok = false;
    std::vector<unsigned char> buf;
    hr = g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &mp);
    if (SUCCEEDED(hr))
    {
        buf.assign((size_t)d.Width * d.Height * 4u, 0);
        const size_t rowBytes = (size_t)d.Width * 4u;
        for (UINT y = 0; y < d.Height; ++y)
            memcpy(&buf[(size_t)y * rowBytes], (const BYTE*)mp.pData + (size_t)y * mp.RowPitch, rowBytes);
        g_ctx->Unmap(st, 0);
    }
    else L("shot: Map 0x%08X\n", (unsigned)hr);
    st->Release();
    if (!buf.empty())
    {
        CLSID pngClsid{};
        if (!PngEncoderClsid(&pngClsid)) { L("shot: encoder PNG ausente\n"); return false; }
        using namespace Gdiplus;
        Bitmap bmp((INT)d.Width, (INT)d.Height, (INT)d.Width * 4, PixelFormat32bppARGB, buf.data());
        const Status st = bmp.GetLastStatus();
        const Status save = bmp.Save(path, &pngClsid, nullptr);
        ok = save == Ok;
        if (!ok) L("shot: gdiplus construtor=%d save=%d\n", (int)st, (int)save);
    }
    L("shot: %ls -> %s\n", path, ok ? "ok" : "FALHOU");
    return ok;
}

// Fotografa uma aba por etapa. Depois da ultima, encerra.
static void ShotStep()
{
    if (g_shotLeft <= 0) return;
    if (--g_shotLeft > 0) return;   // frames de descanso: a aba ja valia deste frame

    struct Shot { const wchar_t* file; int tab; int pending; bool menuOpen; float scroll; };
    // 0=ESP 1=APARENCIA 2=DADOS 3=MIRA 4=GATILHO 5=ATALHOS 6=STATUS (kTabName)
    static const Shot kShots[] = {
        { L"menu_01_esp.png",        0, -1,            true,  0.f    },
        { L"menu_01_esp_baixo.png",  0, -1,            true,  9999.f },
        { L"menu_02_aparencia.png",  1, -1,            true,  0.f    },
        { L"menu_02_apar_baixo.png", 1, -1,            true,  9999.f },
        { L"menu_03_dados.png",      2, -1,            true,  0.f    },
        { L"menu_03_dados_baixo.png",2, -1,            true,  9999.f },
        { L"menu_04_mira.png",       3, -1,            true,  0.f    },
        { L"menu_04_mira_bind.png",  3, ui::BIND_AIM,  true,  0.f    },
        { L"menu_05_gatilho.png",    4, -1,            true,  0.f    },
        { L"menu_05_gat_bind.png",   4, ui::BIND_TRIG, true,  0.f    },
        { L"menu_06_atalhos.png",    5, -1,            true,  0.f    },
        { L"menu_06_atal_baixo.png", 5, -1,            true,  9999.f },
        { L"menu_06_rebind.png",     5, ui::BIND_MENU, true,  0.f    },
        { L"menu_07_status.png",     6, -1,            true,  0.f    },
        { L"menu_07_status_baixo.png", 6, -1,          true,  9999.f },
        { L"menu_fechado.png",       6, -1,            false, 0.f    },
    };
    const int n = (int)(sizeof(kShots) / sizeof(kShots[0]));
    if (g_shotStage >= n) { g_running = false; return; }

    const Shot& k = kShots[g_shotStage];
    if (k.menuOpen != g_menuOpen) MenuSetOpen(ImGui::GetIO(), k.menuOpen);
    CapturePng(k.file);

    // Prepara o PROXIMO quadro: o estado muda agora e so e fotografado no proximo
    // ciclo (a foto acima vale o frame que acabou de ser desenhado).
    ++g_shotStage;
    if (g_shotStage < n)
    {
        const Shot& nx = kShots[g_shotStage];
        ui::g_tab = nx.tab;
        ui::g_pendingBind = nx.pending;
        ui::g_scroll[nx.tab] = nx.scroll;
        if (nx.menuOpen != g_menuOpen) MenuSetOpen(ImGui::GetIO(), nx.menuOpen);
        g_shotLeft = 24;
    }
    else g_running = false;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR, int)
{
    // Garante coordenadas fisicas 1:1 com a janela do jogo em qualquer escala DPI do Windows
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    ParseArgs();
    g_log = _fsopen(g_preview ? "esp_preview.log" : "esp_runtime.log", "w", _SH_DENYNO);
    L("=== marvel-esp (PlayerArray)%s ===\n", g_preview ? " PREVIEW" : "");
    LoadCfg();
    // offsets CONFIRMADOS — nao deixar o resolver sobrescrever
    g_off.psArray = 0x720;  // GameState+0x720 = PlayerArray (CONFIRMED)
    g_off.psName = (int)Off::PlayerNamePrivate;   // semente: reflexao viva = 0x7B8
    g_off.psPawn = (int)Off::PawnPrivate;         // PlayerState+0x798
    g_off.psAlive = (int)Off::bIsAlive;           // bIsAlive
    g_off.psTeam = (int)Off::OriginalTeamID;      // OriginalTeamID

    DWORD gamePid = 0;
    if (!g_preview)
    {
        // O lancador sobe um Marvel-Win64-Shipping.exe que morre em segundos e da
        // lugar ao jogo de verdade (medido 12/10: pid 18164 -> 13124 com 2 MB). O
        // boot antigo resolvia pid e janela UMA vez, nao achava janela (o jogo fica
        // 30-90 s em loading) e morria em MessageBox + return 1 — o menu nunca
        // chegava na tela. Agora o boot ESPERA: exige o MESMO pid com janela valida
        // em 2 ciclos seguidos antes de encostar no driver.
        const ULONGLONG tBoot = GetTickCount64();
        constexpr ULONGLONG WAIT_MS = 240000;
        DWORD stablePid = 0, stableN = 0;
        ULONGLONG nextLog = 0;
        for (;;)
        {
            const DWORD pid = mrv::comm::get_process_id(mrv::comm::target_process_name);
            const HWND hw = pid ? FindGameWindow(pid) : nullptr;
            if (pid && hw && pid == stablePid) ++stableN;
            else { stablePid = pid; stableN = (pid && hw) ? 1 : 0; }
            if (stableN >= 2) { gamePid = pid; g_gameHwnd = hw; break; }
            const ULONGLONG now = GetTickCount64();
            if (now >= nextLog)
            {
                nextLog = now + 5000;
                L("aguardando jogo: pid=%u janela=%s (%llu s do boot)\n",
                  pid, hw ? "achada" : "nenhuma", (now - tBoot) / 1000);
            }
            if (now - tBoot > WAIT_MS)
            {
                L("BOOT ABORTADO: sem pid+janela estaveis em %llu s\n", (now - tBoot) / 1000);
                MessageBoxW(nullptr, L"Marvel-Win64-Shipping.exe nao abriu janela (jogo fechado ou preso no loading).", L"Marvel ESP", MB_ICONWARNING);
                return 1;
            }
            Sleep(1000);
        }

        // So diagnostico: se um dia o jogo subir elevado e nos nao, o hook global
        // passa a ser pulado pelo Windows e a linha abaixo entrega a resposta.
        HANDLE gp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, gamePid);
        const DWORD gameIl = gp ? IntegrityRid(gp) : 0;
        if (gp) CloseHandle(gp);
        L("integridade: nos=%ls jogo=%ls%s\n", IntegrityName(IntegrityHere()),
          IntegrityName(gameIl),
          gameIl > IntegrityHere() ? "  << jogo acima: hook pode nao disparar" : "");

        // Driver e base: mesmo principio — retry com log em vez de abortar no
        // primeiro "nao", e re-resolve o pid se o launcher reiniciar o jogo no
        // meio do boot (senao a base fica morta para sempre).
        ULONGLONG nextStepLog = 0;
        while (!mrv::comm::find_driver())
        {
            const ULONGLONG now = GetTickCount64();
            if (now >= nextStepLog)
            {
                nextStepLog = now + 5000;
                L("driver sem responder (ADMIN? outro processo com o CMD_INIT?) — %llu s\n", (now - tBoot) / 1000);
            }
            if (now - tBoot > WAIT_MS)
            {
                L("BOOT ABORTADO: driver nunca respondeu\n");
                MessageBoxW(nullptr, L"driver nao respondeu (ADMIN?)", L"ESP", MB_ICONERROR);
                return 1;
            }
            Sleep(1000);
        }
        mrv::comm::process_id = (int)gamePid;
        while (!(mrv::comm::base_address = mrv::comm::get_base()))
        {
            const ULONGLONG now = GetTickCount64();
            if (now >= nextStepLog)
            {
                nextStepLog = now + 5000;
                L("base do jogo ainda nao resolvida (pid=%u) — %llu s\n", gamePid, (now - tBoot) / 1000);
            }
            if (now - tBoot > WAIT_MS)
            {
                L("BOOT ABORTADO: base nunca resolvida\n");
                MessageBoxW(nullptr, L"base do jogo nao resolvida", L"ESP", MB_ICONERROR);
                return 1;
            }
            const DWORD pid = mrv::comm::get_process_id(mrv::comm::target_process_name);
            const HWND hw = pid ? FindGameWindow(pid) : nullptr;
            if (pid && hw)
            {
                gamePid = pid; g_gameHwnd = hw;
                mrv::comm::process_id = (int)gamePid;
            }
            Sleep(1000);
        }
        L("pid=%u base=0x%llX\n", gamePid, (unsigned long long)mrv::comm::base_address);
        // AUTO-UPDATE v2: fingerprint do build -> cache multi-build -> pattern
        // scan -> validacao viva. Retry com 5 s: se o mundo ainda nao subiu no
        // boot (validacao transitoria falha), nao usa offsets compilados velhos —
        // revalida os candidatos sem pagar outro scan (memo em memoria).
        const ULONGLONG tAu = GetTickCount64();
        bool auOk = false;
        int auTent = 0;
        for (;;)
        {
            ++auTent;
            auOk = mrv::au::resolve(mrv::comm::base_address);
            if (auOk) break;
            if (GetTickCount64() - tAu >= 180000) break;
            L("auto-update: tentativa %d falhou — nova em 5 s\n", auTent);
            Sleep(5000);
        }
        mrv::au::report();
        if (auOk)
            L("auto-update: OK na tentativa %d (GWorld=0x%X NamePool=0x%X) em %llu s\n",
              auTent, Off::GWorld, Off::NamePool,
              (unsigned long long)((GetTickCount64() - tAu) / 1000));
        else
            L("AUTO-UPDATE FALHOU apos %d tentativas/%llu s — offsets compilados (veja [AUTO] no marvel_debug.log)\n",
              auTent, (unsigned long long)((GetTickCount64() - tAu) / 1000));
        HpCacheSeed();
    }

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"MarvelEspPremium";
    RegisterClassExW(&wc);

    RECT gr{};
    if (g_preview)
    {
        // Bancada: janela propria, 1600x900 centralizada na area de trabalho. Nada de
        // jogo, nada de driver, nada de mouse emprestado — so o desenho.
        RECT wa{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        g_w = (int)Clampf((float)(wa.right - wa.left), 900.f, 1600.f);
        g_h = (int)Clampf((float)(wa.bottom - wa.top), 600.f, 900.f);
        gr.left = wa.left + ((wa.right - wa.left) - g_w) / 2;
        gr.top = wa.top + ((wa.bottom - wa.top) - g_h) / 2;
        gr.right = gr.left + g_w;
        gr.bottom = gr.top + g_h;
        g_clearCol[0] = 0.050f; g_clearCol[1] = 0.056f; g_clearCol[2] = 0.080f; g_clearCol[3] = 1.f;
        g_shotStage = 0;
    }
    else
    {
        gr = ClientOnScreen(g_gameHwnd);
        g_w = gr.right - gr.left;
        g_h = gr.bottom - gr.top;
        if (g_w < 20 || g_h < 20) { g_w = 1280; g_h = 720; }
    }

    const DWORD ex = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP |
                     WS_EX_TRANSPARENT;
    g_ovlHwnd = CreateWindowExW(ex, wc.lpszClassName, L"", WS_POPUP, gr.left, gr.top, g_w, g_h, nullptr, nullptr, hInst,
                                nullptr);
    if (!g_ovlHwnd) { MessageBoxW(nullptr, L"CreateWindow falhou", L"ESP", MB_ICONERROR); return 1; }
    ShowWindow(g_ovlHwnd, SW_SHOWNOACTIVATE);

    if (!CreateDevice()) { MessageBoxW(nullptr, L"D3D falhou", L"ESP", MB_ICONERROR); return 1; }
    if (!CreateComposition(g_w, g_h)) { MessageBoxW(nullptr, L"DirectComposition falhou", L"ESP", MB_ICONERROR); return 1; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ui::BindDefaults();
    aimbot::set_gate(&AimGateForBot);
    ImGui_ImplWin32_Init(g_ovlHwnd);
    ImGui_ImplDX11_Init(g_dev, g_ctx);
    LoadMenuArt();
    ui::InitFonts(g_h);
    if (!g_preview || g_shotLeft == 0) ui::InstallHooks(hInst);

    if (g_preview)
    {
        Gdiplus::GdiplusStartupInput gsi;
        Gdiplus::GdiplusStartup(&g_gdipToken, &gsi, nullptr);
        Snapshot s;
        PreviewScene(s);
        std::lock_guard<std::mutex> lk(g_snapMtx);
        g_snap[g_snapIdx] = std::make_shared<const Snapshot>(std::move(s));
    }
    else
    {
        CreateThread(nullptr, 0, ReaderThread, nullptr, 0, nullptr);
    }

    // Estado inicial: PASSIVO. O boot nao toca em cursor, clip nem foreground —
    // e o jogo continua dono do mouse exatamente como estava.
    io.MouseDrawCursor = false;
    OverlayPassive();
    if (g_preview) MenuSetOpen(io, true);   // na bancada o painel ja nasce aberto
    if (g_preview) { ui::g_tab = 0; ui::g_pendingBind = -1; }

    LARGE_INTEGER freq; QueryPerformanceFrequency(&freq);
    LARGE_INTEGER lastFpsT{}; QueryPerformanceCounter(&lastFpsT);
    int frames = 0; float fps = 0.f;

    // Perfil por fase (so com ML_PROF=1). "Menu pesado" sem numero e opiniao:
    // estas quatro linhas dizem quantos ms a tela gasta em ESP, painel, GPU e no
    // frame inteiro, na mesma moeda do fps que ja aparece no rodape. Sem a
    // variavel de ambiente nenhum QPC extra roda — medir nunca pode custar no
    // que se esta medindo.
    const bool prof = getenv("ML_PROF") != nullptr;
    double pEsp = 0.0, pMenu = 0.0, pGfx = 0.0, pAll = 0.0;
    int pN = 0;
    LARGE_INTEGER pWin{};
    QueryPerformanceCounter(&pWin);
    auto pMs = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
        return freq.QuadPart ? (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)freq.QuadPart : 0.0;
    };

    MSG msg = {};
    while (g_running)
    {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) g_running = false;
        }
        if (!g_running) break;

        // Jogo fechou: solta o canal de kernel e encerra o overlay. O proximo
        // menu (outro jogo) assume via CMD_INIT sem depender deste processo.
        if (!g_preview)
        {
            static ULONGLONG s_nextAlive = 0, s_goneAt = 0;
            const ULONGLONG nowAlive = GetTickCount64();
            if (nowAlive >= s_nextAlive)
            {
                s_nextAlive = nowAlive + 1000;
                if (mrv::comm::target_alive()) s_goneAt = 0;
                else if (!s_goneAt) { s_goneAt = nowAlive; L("jogo sumiu — aguardando 3 s antes de encerrar\n"); }
                else if (nowAlive - s_goneAt >= 3000)
                {
                    L("jogo encerrou — liberando driver e saindo\n");
                    g_running = false;
                }
            }
        }

        LARGE_INTEGER frameT0; QueryPerformanceCounter(&frameT0);
        static LARGE_INTEGER s_prevFrame{};

        // Keybinds por HOOK GLOBAL de teclado/mouse: disparam mesmo sem o jogo (nem o
        // overlay) em foco, e o loop tambem varre GetAsyncKeyState como rede de
        // seguranca se o hook nao puder ser instalado. NADA aqui espera tecla dentro
        // do frame — o rebind e uma maquina de estados nao-bloqueante no menu.
        const int act = g_shotLeft > 0 ? -1 : ui::PollBindAction();
        if (act == ui::BIND_MENU)
        {
            // Fechar NUNCA depende do estado do jogo (menu preso = sem tiro). Abrir
            // exige o jogo em primeiro plano: o painel so existe sobre a janela do
            // jogo — nada de menu aparecendo por cima de outro app (12/10).
            if (g_menuOpen) MenuSetOpen(io, false);
            else if (GetForegroundWindow() == g_gameHwnd) MenuSetOpen(io, true);
            else L("menu: abrir ignorado (jogo nao esta em primeiro plano)\n");
        }
        else if (act == ui::BIND_ESP)
        {
            g_cfg.espEnabled = !g_cfg.espEnabled;
            ui::MarkDirty();
            L("hotkey: ESP %s\n", g_cfg.espEnabled ? "ligado" : "desligado");
        }
        else if (act == ui::BIND_HUD)
        {
            g_cfg.showHud = !g_cfg.showHud;
            ui::MarkDirty();
            L("hotkey: HUD %s\n", g_cfg.showHud ? "ligado" : "desligado");
        }
        else if (act == ui::BIND_EXIT)
        {
            L("hotkey: sair\n");
            // Saida INTENCIONAL: o esp_watch religa o overlay enquanto o jogo viver
            // (cooldown 20 s) e era isso que aparecia como "menu que reinicia
            // mesmo fechado". O marcador some quando a sessao do jogo termina.
            FILE* mk = nullptr;
            if (fopen_s(&mk, ".esp_user_stop", "w") == 0 && mk) { fputs("1\n", mk); fclose(mk); }
            g_running = false;
        }

        // devolve / retoma o foreground sem brigar com apps de terceiros
        PumpForeground();

        // Com o menu aberto o ponteiro e nosso: se o jogo recuperar o foreground ele
        // volta a comer o mouse e a mira gira sozinha com o slider. Retoma, mas no
        // maximo 4x por segundo para nao virar guerra de foco.
        if (g_menuOpen && GetForegroundWindow() == g_gameHwnd && !g_handoffTo)
        {
            // Nao rouba o foco enquanto o usuario segura o botao esquerdo (ex.: arrastando a janela do jogo).
            if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) == 0)
            {
                static ULONGLONG s_nextTake = 0;
                const ULONGLONG now = GetTickCount64();
                if (now >= s_nextTake)
                {
                    s_nextTake = now + 250;
                    L("foco: jogo recuperou o foreground com o menu aberto — retomando\n");
                    WantForeground(g_ovlHwnd);
                }
            }
        }

        // Invariante medida: com o menu fechado o overlay TEM de estar passivo.
        // Se alguem (ou algo) tirar o bit, volta e fica no log.
        // E o overlay NUNCA pode segurar o foreground com o menu fechado: enquanto
        // ele segura, o jogo nao recebe mouse nem tiro — a interferencia que o
        // usuario nao quer. Devolve sempre, sem excecao.
        if (!g_menuOpen)
        {
            const LONG_PTR ex = GetWindowLongPtrW(g_ovlHwnd, GWL_EXSTYLE);
            if (!(ex & WS_EX_TRANSPARENT) || !(ex & WS_EX_NOACTIVATE))
            {
                OverlayPassive();
                L("watchdog: overlay estava ativo com o menu fechado (ex=0x%llX) — corrigido\n",
                  (unsigned long long)ex);
            }
            if (GetForegroundWindow() == g_ovlHwnd && !g_handoffTo)
            {
                static ULONGLONG s_lastGive = 0;
                const ULONGLONG now = GetTickCount64();
                if (now >= s_lastGive)
                {
                    s_lastGive = now + 500;
                    L("watchdog: overlay com o foco e menu fechado — devolvendo 0x%llX\n",
                      (unsigned long long)(uintptr_t)FgOwner());
                    WantForeground(FgOwner());
                }
            }
        }

        FollowGame();

        // Contencao 12/10: overlay so existe com o jogo em primeiro plano (ou o
        // menu segurando o foco). Fora disso a regiao fica vazia — nao desenha e
        // nao e hit-testado: nada de ESP/menu pintando por cima de outros apps.
        if (!g_preview) RegionTick();

        // Re-afirma TOPMOST periodicamente: quando outro app ganha foreground o
        // Windows pode rebaixar o overlay (mesmo com WS_EX_TOPMOST), e o jogo
        // (tambem topmost) fica por cima. A cada ~500ms garante que estamos no topo.
        {
            static ULONGLONG s_topLast = 0;
            const ULONGLONG nowT = GetTickCount64();
            if (nowT - s_topLast > 500)
            {
                s_topLast = nowT;
                const HWND fgNow = GetForegroundWindow();
                if (fgNow != g_ovlHwnd)
                {
                    // So re-afirma se o jogo NAO e o foreground (com jogo em foco o
                    // Windows ja nos mantem no topo; re-afirmar sem necessidade
                    // gera flicker minimo).
                    if (fgNow != g_gameHwnd)
                    {
                        SetWindowPos(g_ovlHwnd, HWND_TOPMOST, 0, 0, 0, 0,
                                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    }
                }
            }
        }

        const float dt = s_prevFrame.QuadPart == 0
                             ? 0.016f
                             : Clampf((float)(frameT0.QuadPart - s_prevFrame.QuadPart) /
                                          (float)freq.QuadPart,
                                      0.f, 0.1f);
        s_prevFrame = frameT0;

        io.DisplaySize = ImVec2((float)g_w, (float)g_h);
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        // Com o menu aberto a posicao do ponteiro vem do ESTADO GLOBAL, nao das
        // mensagens: o backend so alimenta o mouse quando somos o foreground, e no
        // frame em que abrimos (ou quando o jogo rouba o foco) isso deixava o painel
        // sem cursor. Estes eventos sao os ultimos da fila, entao vencem o backend.
        if (g_menuOpen)
        {
            POINT cp{};
            if (GetCursorPos(&cp) && ScreenToClient(g_ovlHwnd, &cp))
                io.AddMousePosEvent((float)cp.x, (float)cp.y);
        }
        ImGui::NewFrame();
        ui::NewFrame(dt);

        std::shared_ptr<const Snapshot> snap;
        {
            std::lock_guard<std::mutex> lk(g_snapMtx);
            snap = g_snap[g_snapIdx];
        }
        if (!snap) snap = std::make_shared<const Snapshot>();
        g_inMatch.store(snap->inMatch, std::memory_order_relaxed);
        // aim: roda todo frame com o snapshot atual
        LARGE_INTEGER tEsp0{};
        if (prof) QueryPerformanceCounter(&tEsp0);
        RunAimbot(*snap);
        RunTrigger(*snap);
        // desenha a partir do snapshot; DrawPlayer projeta cada jogador uma vez
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        DrawEsp(bg, *snap);
        LARGE_INTEGER tMenu0{};
        if (prof) QueryPerformanceCounter(&tMenu0);
        ++frames;
        LARGE_INTEGER nowT; QueryPerformanceCounter(&nowT);
        if ((nowT.QuadPart - lastFpsT.QuadPart) / (double)freq.QuadPart > 0.25)
        {
            fps = frames / (float)((nowT.QuadPart - lastFpsT.QuadPart) / (double)freq.QuadPart);
            frames = 0; lastFpsT = nowT;
        }
        ui::DrawMenu(*snap, fps);
        // Sky color direto via driver de kernel (sem DLL injection / CreateRemoteThread)
        ApplySkyModDirect();

        // Captura de tela sob demanda via .take_shot (roda na sessao interativa do usuario)
        if (GetFileAttributesA("C:\\Users\\pc\\Documents\\mygame\\marvel-esp\\.take_shot") != INVALID_FILE_ATTRIBUTES)
        {
            DeleteFileA("C:\\Users\\pc\\Documents\\mygame\\marvel-esp\\.take_shot");
            const int sw = GetSystemMetrics(SM_CXSCREEN);
            const int sh = GetSystemMetrics(SM_CYSCREEN);
            HDC hdcScr = GetDC(nullptr);
            if (hdcScr && sw > 0 && sh > 0)
            {
                HDC hdcMem = CreateCompatibleDC(hdcScr);
                HBITMAP hbm = CreateCompatibleBitmap(hdcScr, sw, sh);
                HGDIOBJ old = SelectObject(hdcMem, hbm);
                BitBlt(hdcMem, 0, 0, sw, sh, hdcScr, 0, 0, SRCCOPY | CAPTUREBLT);
                BITMAPINFOHEADER bi{};
                bi.biSize = sizeof(bi);
                bi.biWidth = sw;
                bi.biHeight = sh;
                bi.biPlanes = 1;
                bi.biBitCount = 24;
                bi.biCompression = BI_RGB;
                const DWORD rowSize = ((sw * 3 + 3) & ~3);
                const DWORD imgSize = rowSize * sh;
                std::vector<unsigned char> px(imgSize);
                if (GetDIBits(hdcMem, hbm, 0, sh, px.data(), (BITMAPINFO*)&bi, DIB_RGB_COLORS))
                {
                    FILE* bf = nullptr;
                    if (fopen_s(&bf, "C:\\Users\\pc\\.gemini\\antigravity\\brain\\f69c6689-728c-482a-8b4a-a2ad1d5accad\\scratch\\live_marvel.bmp", "wb") == 0 && bf)
                    {
                        BITMAPFILEHEADER bmf{};
                        bmf.bfType = 0x4D42;
                        bmf.bfOffBits = sizeof(bmf) + sizeof(bi);
                        bmf.bfSize = bmf.bfOffBits + imgSize;
                        fwrite(&bmf, 1, sizeof(bmf), bf);
                        fwrite(&bi, 1, sizeof(bi), bf);
                        fwrite(px.data(), 1, imgSize, bf);
                        fclose(bf);
                        L("take_shot: salvo %dx%d\n", sw, sh);
                    }
                }
                SelectObject(hdcMem, old);
                DeleteObject(hbm);
                DeleteDC(hdcMem);
                ReleaseDC(nullptr, hdcScr);
            }
        }
        DrawWatermark(bg, *snap, fps);
        DrawHud(bg, *snap, fps);
        LARGE_INTEGER tGfx0{};
        if (prof) QueryPerformanceCounter(&tGfx0);

        ImGui::Render();
        if (g_rtv)
        {
            g_ctx->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_ctx->ClearRenderTargetView(g_rtv, g_clearCol);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            ShotStep();   // copia o buffer antes de entrega-lo ao compositor
            g_swap->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        }

        // Timing medido no QPC em vez de Sleep(2) solto: teto de 120fps e, dentro do
        // resto da fatia, uma espera que ACORDA com mensagem de mouse/teclado (nada de
        // Sleeping cego atrasando o clique do menu). CPU do overlay cai de saturado
        // para uma fracao, e a latencia continua sendo no maximo 1 frame do leitor.
        LARGE_INTEGER after{};
        QueryPerformanceCounter(&after);
        const double spent = (double)(after.QuadPart - frameT0.QuadPart) / (double)freq.QuadPart;
        const double budget = 1.0 / 120.0;
        if (spent < budget)
        {
            const DWORD ms = (DWORD)((budget - spent) * 1000.0);
            if (ms > 0)
                MsgWaitForMultipleObjectsEx(0, nullptr, ms, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        }

        if (prof)
        {
            pEsp += pMs(tEsp0, tMenu0);
            pMenu += pMs(tMenu0, tGfx0);
            pGfx += pMs(tGfx0, after);
            pAll += pMs(frameT0, after);
            ++pN;
            // Tambem ao trocar de aba: o banco de fotos (--shot) passa por todas as
            // abas em ~0,2 s cada uma, e uma janela-only-de-1s nunca gravaria a
            // medida da aba seguinte. Assim cada aba sai com o seu proprio numero.
            static int pTab = -99;
            const bool trocou = ui::g_tab != pTab;
            if (trocou || (after.QuadPart - pWin.QuadPart) / (double)freq.QuadPart > 1.0)
            {
                const int n = pN > 0 ? pN : 1;
                L("perf: aba %d | %d frames | %.0f fps | esp %.2f ms | painel %.2f ms | gpu %.2f ms | "
                  "frame %.2f ms | cmds %d vtx %d | menu %d\n",
                  ui::g_tab, pN, fps, pEsp / n, pMenu / n, pGfx / n, pAll / n,
                  ui::g_menuCmds, ui::g_menuVtx, g_menuOpen ? 1 : 0);
                pEsp = pMenu = pGfx = pAll = 0.0;
                pN = 0;
                pWin = after;
                pTab = ui::g_tab;
            }
        }
    }

    ui::RemoveHooks();
    // Sair com o menu aberto nao pode deixar o jogo sem dono do mouse: se ainda
    // somos o foreground, devolvemos antes de destruir a janela.
    if (g_menuOpen) { g_menuOpen = false; OverlayPassive(); }
    if (GetForegroundWindow() == g_ovlHwnd) TakeForeground(FgOwner());
    ui::FlushDirty();
    SaveCfg();
    RestoreSkyModDirect();
    mrv::skyhook::g_skyClient.Shutdown();
    mrv::comm::disconnect();
    if (g_gdipToken) Gdiplus::GdiplusShutdown(g_gdipToken);
    ReleaseMenuArt();
    L("encerrando\n");
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    ReleaseRTV();
    if (g_dcompVisual) g_dcompVisual->Release();
    if (g_dcompTarget) g_dcompTarget->Release();
    if (g_dcompDev) g_dcompDev->Release();
    if (g_swap) g_swap->Release();
    if (g_ctx) g_ctx->Release();
    if (g_dev) g_dev->Release();
    if (g_ovlHwnd) DestroyWindow(g_ovlHwnd);
    if (g_log) fclose(g_log);
    return 0;
}
