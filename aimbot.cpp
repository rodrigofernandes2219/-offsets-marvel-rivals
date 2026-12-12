// Aimbot — mouse_move via driver (inject de movimento). O ControlRotation write
// nao funciona neste build (server-authoritative / clamped). O mouse_move e
// processado naturalmente pelo jogo.
// Tracking VIVO por PlayerState: cada frame re-le o osso do alvo travado,
// entao anda junto com o boneco. Anti-flick: passo angular limitado por frame.
// Predicao de lead: compensa velocidade linear do alvo (uu/s).
#include "aimbot.hpp"
#include "comm.hpp"
#include "offsets.hpp"
#include <cmath>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdarg>

namespace {
    // using aimbot::s_lockPs; // removed to fix C2039 error: s_lockPs must be accessed via aimbot:: namespace
    bool s_active = false;
    float s_tgtSX = 0.f, s_tgtSY = 0.f;
    bool s_tgtOnScreen = false;

    // trava de alvo por identidade (PlayerState) — posicao e ATUALIZADA todo frame
    bool s_locked = false;
    bool s_wasLocked = false;
    int  s_noTargetStreak = 0;
    double s_lockX = 0, s_lockY = 0, s_lockZ = 0;
    float s_lockDist = 0;
    float s_lockVX = 0, s_lockVY = 0, s_lockVZ = 0;  // velocidade do alvo travado
    bool  s_lockHasVel = false;
    uintptr_t s_lastLockPs = 0;
    int s_lockStreak = 0;

    // ── JANELA DO JOGO: apenas puxa quando o Marvel Rivals estiver em foreground ──────
    static HWND s_gameWnd = nullptr;
    static void ensureGameWnd()
    {
        if (s_gameWnd) return;
        // Primeiro: encontrar o PID do processo Marvel-Win64-Shipping.exe
        HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        s_gameWnd = nullptr;
        if (hSnap != INVALID_HANDLE_VALUE)
        {
            PROCESSENTRY32W pe{};
            pe.dwSize = sizeof(pe);
            if (Process32FirstW(hSnap, &pe))
            {
                do
                {
                    if (wcscmp(pe.szExeFile, L"Marvel-Win64-Shipping.exe") == 0)
                    {
                        // Agora encontrar a janela deste PID
                        EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL {
                            DWORD pid;
                            GetWindowThreadProcessId(hWnd, &pid);
                            if (pid == (DWORD)lParam)
                            {
                                *(HWND*)lParam = hWnd;
                                return FALSE; // pare a busca
                            }
                            return TRUE;
                        }, reinterpret_cast<LPARAM>(&s_gameWnd));
                        break;
                    }
                } while (Process32NextW(hSnap, &pe));
            }
            CloseHandle(hSnap);
        }
    }
    // -------------------------------------------------------------------------------

    // ── GANHO MEDIDO (grau por contagem de mouse), por eixo e COM SIGNO ──────
    // O mouse_move do driver entrega CONTAGENS, nao pixels. Quem converte
    // grau->contagem e o ganho real do jogo — e ele nunca foi chutado a dedo no
    // rage: medido em partida deu +0,1555 (yaw) / -0,1089 (pitch) deg/count.
    // O mouse_move do driver entrega CONTAGENS, nao pixels. Quem converte
    // grau->contagem e o ganho real do jogo, e ele so vale se for MEDIDO em
    // partida: o rage deu +0,1555/-0,1089 e o Marvel Rivals, ao vivo no AIMSTAT
    // de 12/10, +0,1344/-0,1040 deg/conta com cal=1. O seed comeca nesse vizinho
    // (0,10) e vira EMA do que a camera andou dividido pelo que mandamos — so
    // quando os sinais concordam (movimento do jogador nao correlaciona).
    // Seed longe do real custava caro: com 0,02 o controller pedia 6,7x mais
    // contas do que devia ate cal=1 e a camera girava isso tudo (o flick da
    // partida). Com seed vizinho, o teto de 40 contas ja vale ~5 graus/pacote,
    // que e exatamente o anti-flick desejado.
    double s_gainY = 0.10, s_gainP = -0.10;   // deg/count (seed; calibrated below)
    bool   s_gainOk = false;
    int    s_gainN = 0;
    long   s_calCX = 0, s_calCY = 0;           // soma de contas pedidas na janela
    int    s_rejY = 0, s_rejP = 0;             // janelas seguidas fora da banda
    double s_rejCandY = 0, s_rejCandP = 0;     // ultimo candidato reprovado (cluster)
    double s_agCandY = 0, s_agCandP = 0;       // janela anterior do cold start
    bool   s_agHasY = false, s_agHasP = false;
    double s_errSum = 0; int s_errN = 0;       // erro medio da janela (graus)
    // contabilidade da janela de 1s (calibracao + AIMSTAT)
    double s_pediuY = 0, s_pediuP = 0, s_andouY = 0, s_andouP = 0;
    ULONGLONG s_calT = 0;

    // ── PENDENCIA ("em voo") ─────────────────────────────────────────────────
    // Contas ja enviadas que a leitura da camera ainda nao mostrou. Modelada por
    // JANELA DE TEMPO: só vale o que foi enviado ha menos de FLIGHT_MS.
    // Acumular e descontar (a versao anterior) deixa VIESES permanente — com o
    // ganho 4% acima do real o saldo cresce mais rapido do que drena, assenta em
    // ~0,5 grau e a mira para 0,85 grau do osso para sempre (medido no selftest).
    // Pacote velho sai da janela sozinho, entao nao existe como criar vies.
    constexpr ULONGLONG FLIGHT_MS = 100;   // latencia input->camera + folga
    constexpr int FLIGHT_N = 8;            // >= FLIGHT_MS/PKG_MS + 1
    struct Packet { double dY, dP; int cYaw, cPitch; ULONGLONG t; };
    Packet s_flight[FLIGHT_N] = {};
    int s_flightI = 0;

    // Baseline da realimentacao de velocidade: o angulo do alvo no ultimo pacote.
    double s_wantYpkt = 0, s_wantPpkt = 0;
    bool   s_wantPktOk = false;

    void FlightPush(double dY, double dP, int cYaw, int cPitch, ULONGLONG now)
    {
        s_flight[s_flightI].dY = dY; s_flight[s_flightI].dP = dP;
        s_flight[s_flightI].cYaw = cYaw; s_flight[s_flightI].cPitch = cPitch;
        s_flight[s_flightI].t = now;
        s_flightI = (s_flightI + 1) % FLIGHT_N;
    }
    void FlightClear()
    {
        for (int i = 0; i < FLIGHT_N; ++i) s_flight[i].t = 0;
        s_flightI = 0;
    }
    // Toda vez que o canal e religado (tecla nova, alvo novo) o "em voo" e a
    // baseline de velocidade morrem juntos — senao o primeiro pacote do alvo novo
    // carregaria o deslocamento do alvo ANTIGO como realimentacao.
    void ChannelReset()
    {
        FlightClear(); s_wantPktOk = false;
        // A janela de contabilidade morre junto: com s_obsT=0 o proximo frame
        // so re-estampa a observacao e os graus que estavam em voo se perdem.
        // Deixar as contas delas em s_calCX daria numerador sem denominador —
        // o mesmo vies de 2x que a janela carrega agora corrige.
        s_calCX = 0; s_calCY = 0;
        s_pediuY = 0; s_pediuP = 0; s_andouY = 0; s_andouP = 0;
        s_errSum = 0; s_errN = 0; s_calT = 0;
    }
    void FlightSum(ULONGLONG now, double& penY, double& penP)
    {
        penY = 0; penP = 0;
        for (int i = 0; i < FLIGHT_N; ++i)
        {
            const ULONGLONG t = s_flight[i].t;
            if (t == 0 || now < t || now - t > FLIGHT_MS) continue;
            penY += s_flight[i].dY; penP += s_flight[i].dP;
        }
    }
    // Contas AINDA em voo (enviadas ha menos de FLIGHT_MS). Servem a CalibFrame:
    // o efeito delas so aparece na camera DEPOIS do fechamento da janela, entao
    // contar essas contas nesta janela e jogar os graus na proxima cria um par
    // desbalanceado — com pacote gordo (pull-in com ganho errado) o erro passa de
    // 2x. Elas vao para o proximo ciclo junto com o grau que ainda vao produzir.
    void FlightCounts(ULONGLONG now, int& cYaw, int& cPitch)
    {
        cYaw = 0; cPitch = 0;
        for (int i = 0; i < FLIGHT_N; ++i)
        {
            const ULONGLONG t = s_flight[i].t;
            if (t == 0 || now < t || now - t > FLIGHT_MS) continue;
            cYaw += s_flight[i].cYaw; cPitch += s_flight[i].cPitch;
        }
    }

    constexpr ULONGLONG PKG_MS = 30;           // cadencia de pacotes (~33 Hz)

    double s_obsYaw = 0, s_obsPitch = 0;       // ultima rotacao observada
    ULONGLONG s_obsT = 0;

    ULONGLONG s_pktT = 0;                      // ultimo pacote enviado

    // telemetria de 1s (AIMSTAT) — a prova de que o canal existe
    long   s_tickN = 0, s_pktN = 0;

    FILE* s_dbg = nullptr;
    int s_dbgFrame = 0;
    void Dbg(const char* fmt, ...)
    {
        if (!s_dbg) {
            s_dbg = fopen("aimbot_debug.log", "w");
            if (!s_dbg) return;
        }
        va_list ap; va_start(ap, fmt);
        vfprintf(s_dbg, fmt, ap);
        va_end(ap);
        fflush(s_dbg);
    }

    float Clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

    float AngleDiff(float a, float b)
    {
        float d = a - b;
        while (d > 180.f) d -= 360.f;
        while (d < -180.f) d += 360.f;
        return d;
    }

    double Wrap180(double a)
    {
        while (a > 180.0) a -= 360.0;
        while (a < -180.0) a += 360.0;
        return a;
    }
}

struct AimConfig
{
    bool enabled;
    int  bone;        // 0=cabeca 1=peito 2=quadril 3=nearest
    float smooth;
    float fovPx;
    float maxDist;
    float height;
    bool  onlyEnemy;
    bool  visCheck;
    bool  predict;    // lead por velocidade
    float predMul;    // multiplicador de lead (0=off, 1=full)
};

struct AimInput
{
    double camX, camY, camZ;
    double pitch, yaw;
    float  fov;
    uintptr_t pc;
    int ctrlRotOff;
    uintptr_t pcm;
    int screenW, screenH;
    const AimPlayer* players;
    int playerCount;
};

static AimConfig s_cfg{};
static AimInput  s_in{};
static aimbot::GateFn s_gate = nullptr;

void aimbot::set_gate(aimbot::GateFn fn) { s_gate = fn; }

void aimbot::set_config(bool enabled, int bone, float smooth, float fovPx,
                        float maxDist, float height, bool onlyEnemy, bool visCheck,
                        bool predict, float predMul)
{
    s_cfg.enabled = enabled; s_cfg.bone = bone;
    s_cfg.smooth = Clampf(smooth, 1.f, 20.f);
    s_cfg.fovPx = fovPx; s_cfg.maxDist = maxDist;
    s_cfg.height = height; s_cfg.onlyEnemy = onlyEnemy;
    s_cfg.visCheck = visCheck;
    s_cfg.predict = predict;
    s_cfg.predMul = Clampf(predMul, 0.f, 2.f);
}

void aimbot::set_input(double camX, double camY, double camZ,
                       double pitch, double yaw, float fov,
                       uintptr_t pc, int ctrlRotOff,
                       uintptr_t pcm, int w, int h,
                       const AimPlayer* players, int count)
{
    s_in.camX = camX; s_in.camY = camY; s_in.camZ = camZ;
    s_in.pitch = pitch; s_in.yaw = yaw; s_in.fov = fov;
    s_in.pc = pc; s_in.ctrlRotOff = ctrlRotOff;
    s_in.pcm = pcm; s_in.screenW = w; s_in.screenH = h;
    s_in.players = players; s_in.playerCount = count;
}

// ── FEEDBACK DO CANAL: CalibFrame ───────────────────────────────────────────
// O canal vivo da mira e mouse_move do driver, que entrega CONTAGENS. Para
// transformar erro-em-graus em contagens precisa do ganho (deg/count) do jogo,
// e o ganho so vale se for MEDIDO em partida — chutado a dedo ele vira o
// "oscila e nunca assenta" classico. Aqui cada frame compara a rotacao lida com
// a amostra anterior e acumula, numa janela de 1s: contas enviadas (pedimos) vs
// graus andados (a camera mostrou). O ganho so entra no EMA quando os sinais
// concordam — movimento do proprio jogador nao correlaciona com o pedido.
static void CalibFrame(double curYaw, double curPitch)
{
    const ULONGLONG now = GetTickCount64();
    if (s_obsT == 0)
    {
        s_obsYaw = curYaw; s_obsPitch = curPitch; s_obsT = now; s_calT = now;
        return;
    }
    const double dY = Wrap180(curYaw - s_obsYaw);
    const double dP = curPitch - s_obsPitch;
    s_obsYaw = curYaw; s_obsPitch = curPitch;

    s_andouY += dY; s_andouP += dP;
    if (now - s_calT < 1000) return;

    // Janela de 1s inteira, autoconsistente: graus NET que a camera andou sobre
    // contas NET que mandamos. Numerador e denominador cobrem o MESMO conjunto
    // agora — antes o numerador era podado frame a frame (só entrava o dY cujo
    // sinal batia com o saldo de contas daquele instante) e o denominador somava
    // todo pacote. Com sensibilidade alta um pacote vale 2-5 graus e seu efeito
    // cai no frame seguinte ao da virada do saldo: as contas ficavam contadas e o
    // grau jogado fora. Medido no selftest com o ganho real do Marvel (0,1344):
    // recuperou 0,0619 — 2,15x abaixo. O filtro entao subiu de granularidade: a
    // janela vale se o sinal NET concordar com contas x ganho; se nao concordar,
    // a janela inteira e descartada (o proprio jogador mexeu o mouse junto), em
    // vez de podar amostra por amostra.
    const bool signY = (s_andouY > 0) == ((double)s_calCX * s_gainY > 0);
    const bool signP = (s_andouP > 0) == ((double)s_calCY * s_gainP > 0);

    // Duas fases, porque o frio e o quente tem venenos diferentes:
    //
    // A) antes de cal=1 — a janela so vale se a ANTERIOR concordar com ela (2x).
    //    Sozinha, uma janela em que a mao do jogador anda contra o pedido quase
    //    cancela o NET e a razao sai ~0,004 grau/conta: adotada a dedo, a mira
    //    passa a mandar 30x mais contas do que precisa (medido no selftest com
    //    mao: residual -137 graus, camera virando turbilhao). Duas janelas
    //    seguidas de contaminacao raramente caem no mesmo numero; uma
    //    sensibilidade nova e estavel cai. Custa 1 s de cold start.
    // B) depois de cal=1 — banda estreita e ASSIMETRICA, [0,8x .. 1,25x]:
    //    - para CIMA a mira fica conservadora (manda menos contas do que a
    //      camera anda): o residual atrasa um pouco, NAO oscila;
    //    - para BAIXO e o veneno medido ao vivo 12/10 (pitch -0,1040 -> -0,0509
    //      em ~2 min): o "em voo" vale metade do real, o controller Overshoota e
    //      o err fica preso oscilando em ±1,4 grau — a mira nunca assenta.
    //    Sem a banda a mao empurra o EMA degrau em degrau (toda janela
    //    contaminada cabe em 2x) ate 1,6x o valor real, medido no selftest.
    //    Re-baseline: troca de sensibilidade no meio da partida tambem cairia
    //    fora para sempre, entao 8 janelas seguidas reprovadas CUJOS CANDIDATOS
    //    CONCORDAM entre si viram medida de verdade e reposicionam o ganho.
    auto concorda = [](double g, double& cand, bool& has) -> bool
    {
        const bool sim = has && std::fabs(cand) > 1e-9 &&
            std::fabs(g) >= 0.5 * std::fabs(cand) && std::fabs(g) <= 2.0 * std::fabs(cand);
        cand = g; has = true;
        return sim;
    };
    auto plausivel = [](double g, double cur, double& lastRej, int& rej) -> int
    {
        const double a = std::fabs(g), b = std::fabs(cur);
        if (a >= 0.8 * b && a <= 1.25 * b) { rej = 0; lastRej = 0; return 1; }
        const bool igual = lastRej > 0 &&
            a >= 0.8 * lastRej && a <= 1.25 * lastRej;
        lastRej = a;
        if (igual && ++rej >= 8) { rej = 0; lastRej = 0; return 2; }
        return 0;
    };

    if (std::fabs(s_calCX) >= 8 && std::fabs(s_andouY) >= 0.20 && signY)
    {
        const double g = s_andouY / (double)s_calCX;
        if (std::fabs(g) > 0.0005 && std::fabs(g) < 0.5)
        {
            int ok = 0;
            if (!s_gainOk) ok = concorda(g, s_agCandY, s_agHasY) ? 3 : 0;
            else ok = plausivel(g, s_gainY, s_rejCandY, s_rejY);
            if (ok == 2 || ok == 3) s_gainY = g;
            else if (ok == 1) s_gainY = s_gainY * 0.75 + g * 0.25;
            if (ok) s_gainN++;
        }
    }
    if (std::fabs(s_calCY) >= 8 && std::fabs(s_andouP) >= 0.20 && signP)
    {
        const double g = s_andouP / (double)s_calCY;
        if (std::fabs(g) > 0.0005 && std::fabs(g) < 0.5)
        {
            int ok = 0;
            if (!s_gainOk) ok = concorda(g, s_agCandP, s_agHasP) ? 3 : 0;
            else ok = plausivel(g, s_gainP, s_rejCandP, s_rejP);
            if (ok == 2 || ok == 3) s_gainP = g;
            else if (ok == 1) s_gainP = s_gainP * 0.75 + g * 0.25;
            if (ok) s_gainN++;
        }
    }
    // Duas adocoes bastam (cada adocao no cold start ja custou duas janelas que
    // concordaram, ~4 s de boot): o EMA aperta depois e o teto de gr/pacote so
    // libera com cal=1 — antes disso o passo e limitado em contas.
    s_gainOk = s_gainN >= 2;

    // AIMSTAT: a linha que fecha o caso. pediu != 0 com andou == 0 = canal morto
    // (injecao nao chega na camera). pediu e andou na mesma direcao e na proporcao
    // do ganho = canal vivo e o calculo esta certo. erro_medio = media do erro
    // angular da janela em graus — a medida de qualidade do rastreamento, sem
    // precisar reler 5000 linhas de 'err=' atras do pico.
    Dbg("AIMSTAT ticks=%d pkg=%d cal=%d ganho=(%.4f,%.4f) pediu=(%.1f,%.1f) andou=(%.2f,%.2f) erro_medio=%.2f amostras=%d\n",
        (int)s_tickN, (int)s_pktN, s_gainOk ? 1 : 0, s_gainY, s_gainP,
        s_pediuY, s_pediuP, s_andouY, s_andouP,
        s_errN > 0 ? s_errSum / s_errN : 0.0, s_gainN);

    // VEREDITO por janela: a linha que responde a pergunta sozinha na proxima
    // partida, sem ninguem reler 5000 linhas. pediu e andou na mesma proporcao =
    // canal vivo e o calculo certo; andou ~0 com pediu grande = a injecao nao
    // chega na camera (ou a leitura da camera esta congelada — a linha 'camera:
    // layout' do reader diz qual dos dois).
    {
        // Só o EIXO DOMINANTE (o que mais pediu) e julgado, COM sinal. Somar
        // |pediu| dos dois eixos contra |andou| dos dois dava falso ATRASADO ao
        // vivo: o jogador gira o yaw com a propria mao e o modulo dessa andada
        // entrava na conta do pitch pedido — o prop saia 2,0-3,7 por isso, nao
        // por Overshoot.
        const bool usaY = std::fabs(s_pediuY) >= std::fabs(s_pediuP);
        const double ped  = usaY ? s_pediuY : s_pediuP;
        const double ande = usaY ? s_andouY : s_andouP;
        if (std::fabs(ped) >= 3.0)
        {
            const double prop = std::fabs(ande) / std::fabs(ped);
            const bool avesso = ((ande > 0) != (ped > 0)) && std::fabs(ande) > 0.05;
            Dbg("VEREDITO canal=%s eixo=%s pediu=%.1fdeg andou=%.2fdeg prop=%.2f cal=%d pkg=%d\n",
                avesso ? "MORTO(andou no SENTIDO OPOSTO ao pedido)"
                : (prop >= 0.4 && prop <= 2.5 ? "VIVO"
                   : (prop < 0.15 ? "MORTO(mouse_move nao gira a camera)"
                                  : "ATRASADO(camera nao acompanha o pedido)")),
                usaY ? "yaw" : "pitch", ped, ande, prop, s_gainOk ? 1 : 0, (int)s_pktN);
        }
    }
    s_tickN = 0; s_pktN = 0;
    s_errSum = 0; s_errN = 0;
    {
        // Contas em voo no fechamento NAO pertencem a esta janela: o grau delas
        // so vai aparecer depois. Vao junto para a proxima, com o pedido
        // projetado proporcional, para numerador e denominador continuarem sendo
        // o mesmo conjunto.
        int vcYaw = 0, vcPitch = 0;
        FlightCounts(now, vcYaw, vcPitch);
        s_calCX = vcYaw; s_calCY = vcPitch;
        s_pediuY = (double)vcYaw * s_gainY; s_pediuP = (double)vcPitch * s_gainP;
    }
    s_andouY = 0; s_andouP = 0;
    s_calT = now;
}

static bool RefreshLockPos(const AimPlayer*& outPl)
{
    if (!aimbot::s_lockPs) return false;
    for (int i = 0; i < s_in.playerCount; ++i)
    {
        const AimPlayer& pl = s_in.players[i];
        if (pl.ps != s_lockPs) continue;
        if (!pl.posOk || pl.self || !pl.alive) { outPl = nullptr; return false; }
        if (s_cfg.onlyEnemy && !pl.enemy) { outPl = nullptr; return false; }
        outPl = &pl;
        return true;
    }
    outPl = nullptr;
    return false;
}

static void BonePoint(const AimPlayer& pl, double& tx, double& ty, double& tz,
                      double camX, double camY, double camZ)
{
    if (pl.hasBones && s_cfg.bone != 3)
    {
        switch (s_cfg.bone)
        {
        case 1:  tx = pl.chestX; ty = pl.chestY; tz = pl.chestZ; break;
        case 2:  tx = pl.hipX;   ty = pl.hipY;   tz = pl.hipZ;   break;
        default: tx = pl.headX;  ty = pl.headY;  tz = pl.headZ;  break; // 0 = cabeca
        }
        return;
    }
    if (pl.hasBones && s_cfg.bone == 3)
    {
        const double cands[3][3] = {
            { pl.headX, pl.headY, pl.headZ },
            { pl.chestX, pl.chestY, pl.chestZ },
            { pl.hipX, pl.hipY, pl.hipZ }
        };
        // nearest = menor distancia angular da camera (mais perto da mira real)
        double bestScore = 1e18; int bi = 0;
        for (int k = 0; k < 3; ++k)
        {
            const double dx = cands[k][0] - camX, dy = cands[k][1] - camY, dz = cands[k][2] - camZ;
            const double d2 = dx*dx + dy*dy + dz*dz;
            if (d2 < bestScore) { bestScore = d2; bi = k; }
        }
        tx = cands[bi][0]; ty = cands[bi][1]; tz = cands[bi][2];
        return;
    }
    if (pl.hasBones)
    {
        if (s_cfg.bone == 0) { tx = pl.headX;  ty = pl.headY;  tz = pl.headZ;  }
        else if (s_cfg.bone == 1) { tx = pl.chestX; ty = pl.chestY; tz = pl.chestZ; }
        else if (s_cfg.bone == 2) { tx = pl.hipX;   ty = pl.hipY;   tz = pl.hipZ; }
        return;
    }
    tx = pl.wx; ty = pl.wy;
    tz = pl.wz + s_cfg.height * (s_cfg.bone == 1 ? 0.65f : (s_cfg.bone == 2 ? 0.45f : 0.92f));
}

static void AimRun()
{
    ensureGameWnd();
    if (!s_gameWnd || GetForegroundWindow() != s_gameWnd)
    {
        s_active = false; s_tgtOnScreen = false;
        return;
    }

    if (!s_cfg.enabled || !s_in.pcm || s_in.screenW <= 0)
    {
        s_active = false; s_tgtOnScreen = false;
        return;
    }

    if (s_gate && !s_gate())
    {
        if (s_wasLocked) Dbg("SOLTA tecla liberada (tgt ps=0x%llX em %.0f,%.0f,%.0f)\n",
                             (unsigned long long)aimbot::s_lockPs, s_lockX, s_lockY, s_lockZ);
        s_active = false; s_tgtOnScreen = false;
        s_locked = false; s_wasLocked = false; aimbot::s_lockPs = 0;
        s_noTargetStreak = 0;
        ChannelReset(); s_pktT = 0;
        s_obsT = 0;
        return;
    }

    const double p = s_in.pitch * 3.141592653589793 / 180.0;
    const double y = s_in.yaw * 3.141592653589793 / 180.0;
    const double sp = sin(p), cp = cos(p), sy = sin(y), cy = cos(y);
    // CameraCache: pitch+ = olhar para CIMA (Forward.Z = sin(pitch)) — igual ao ESP
    const double fx = cp * cy, fy = cp * sy, fz = sp;
    const double rx = -sy, ry = cy, rz = 0.0;
    const double ux = -sp * cy, uy = -sp * sy, uz = cp;
    const double fovRad = (s_in.fov > 1.f ? s_in.fov : 90.f) * 3.141592653589793 / 180.0;
    const double focal = (s_in.screenW / 2.0) / tan(fovRad / 2.0);
    const float cx = s_in.screenW * 0.5f, cyy = s_in.screenH * 0.5f;

    // Feedback da mira = rotacao do CameraCache (POV). O ControlRotation do PC nao
    // reflete mouse_move neste build, entao o canal e provado por pediu/andou
    // (CalibFrame), nunca por leitura de memoria de rotacao.
    double curPitch = s_in.pitch, curYaw = s_in.yaw;
    CalibFrame(curYaw, curPitch);
    s_tickN++;

    // refresh do alvo travado (tracking vivo)
    const AimPlayer* lockedPl = nullptr;
    if (s_locked)
    {
        if (!RefreshLockPos(lockedPl))
        {
            s_lastLockPs = aimbot::s_lockPs;  // guardar PlayerState para tentativa de re-lock
            s_lockStreak = 0;
            Dbg("SOLTA alvo sumiu/morreu ps=0x%llX\n", (unsigned long long)aimbot::s_lockPs);
            s_locked = false; s_wasLocked = false; aimbot::s_lockPs = 0;
            ChannelReset();
        }
        else
        {
            s_lockStreak++;
            double tx, ty, tz;
            BonePoint(*lockedPl, tx, ty, tz, s_in.camX, s_in.camY, s_in.camZ);
            // predicao de lead: extrapola pela velocidade * tempo de voo estimado
            if (s_cfg.predict && lockedPl->hasVel && s_cfg.predMul > 0.f)
            {
                const double dx0 = tx - s_in.camX, dy0 = ty - s_in.camY, dz0 = tz - s_in.camZ;
                const double dist = std::sqrt(dx0*dx0 + dy0*dy0 + dz0*dz0);
                // tempo de voo aproximado: distancia / 15000 uu/s (bala media) * mul
                const double tof = (dist / 15000.0) * s_cfg.predMul;
                tx += lockedPl->vx * tof;
                ty += lockedPl->vy * tof;
                tz += lockedPl->vz * tof;
            }
            const double dx = tx - s_in.camX, dy = ty - s_in.camY, dz = tz - s_in.camZ;
            const double depth = dx * fx + dy * fy + dz * fz;
            if (depth > 10.0)
            {
                s_lockX = tx; s_lockY = ty; s_lockZ = tz;
                s_lockDist = lockedPl->dist;
                s_lockVX = lockedPl->vx; s_lockVY = lockedPl->vy; s_lockVZ = lockedPl->vz;
                s_lockHasVel = lockedPl->hasVel;
            }
            else
            {
                s_lastLockPs = s_lockPs;  // guardar PlayerState para tentativa de re-lock
                s_lockStreak = 0;
                Dbg("SOLTA depth baixa (%.0f)\n", depth);
                s_locked = false; s_wasLocked = false; s_lockPs = 0;
                ChannelReset();
            }
        }
    }

    double btX = s_lockX, btY = s_lockY, btZ = s_lockZ;
    float btSX = 0, btSY = 0;
    bool found = s_locked;

    if (!s_locked)
    {
        // tentativa prioritária: re-lock no PlayerState anterior
        if (s_lastLockPs)
        {
            bool foundPrev = false;
            for (int i = 0; i < s_in.playerCount; ++i)
            {
                const AimPlayer& pl = s_in.players[i];
                if (pl.ps != s_lastLockPs) continue;
                if (!pl.posOk || pl.self || !pl.alive) continue;
                if (s_cfg.onlyEnemy && !pl.enemy) continue;
                if (pl.dist > s_cfg.maxDist) continue;
                if (s_cfg.visCheck && !pl.vis) continue;

                double tx, ty, tz;
                BonePoint(pl, tx, ty, tz, s_in.camX, s_in.camY, s_in.camZ);
                if (s_cfg.predict && pl.hasVel && s_cfg.predMul > 0.f)
                {
                    const double dx0 = tx - s_in.camX, dy0 = ty - s_in.camY, dz0 = tz - s_in.camZ;
                    const double dist = std::sqrt(dx0*dx0 + dy0*dy0 + dz0*dz0);
                    const double tof = (dist / 15000.0) * s_cfg.predMul;
                    tx += pl.vx * tof; ty += pl.vy * tof; tz += pl.vz * tof;
                }

                const double dx = tx - s_in.camX, dy = ty - s_in.camY, dz = tz - s_in.camZ;
                const double depth = dx * fx + dy * fy + dz * fz;
                if (depth < 10.0) continue;
                const double tX = dx * rx + dy * ry + dz * rz;
                const double tY = dx * ux + dy * uy + dz * uz;
                const float sx = (float)(s_in.screenW / 2.0 + tX * focal / depth);
                const float sy2 = (float)(s_in.screenH / 2.0 - tY * focal / depth);

                const float ddx = sx - cx, ddy = sy2 - cyy;
                const float dist2 = ddx * ddx + ddy * ddy;
                if (dist2 > s_cfg.fovPx * s_cfg.fovPx) continue;

                const float score = std::sqrt(dist2) + pl.dist * 0.001f;
                if (score < 1e9f) { foundPrev = true; s_lockPs = pl.ps; btX = tx; btY = ty; btZ = tz; btSX = sx; btSY = sy2; break; }
            }
            if (foundPrev)
            {
                s_locked = true;
                s_lockX = btX; s_lockY = btY; s_lockZ = btZ;
                s_lockStreak = 1;
                if (!s_wasLocked)
                {
                    const double dx = btX - s_in.camX, dy = btY - s_in.camY, dz = btZ - s_in.camZ;
                    Dbg("RE-LOCK ps=0x%llX (last lock) pos=(%.0f,%.0f,%.0f)\n",
                        (unsigned long long)s_lockPs, btX, btY, btZ);
                }
            }
            else
            {
                s_lockStreak = 0;
            }
        }

        if (!s_locked)
        {
            float bestScore = 1e9f;
            for (int i = 0; i < s_in.playerCount; ++i)
            {
                const AimPlayer& pl = s_in.players[i];
                if (!pl.posOk || pl.self || !pl.alive) continue;
                if (s_cfg.onlyEnemy && !pl.enemy) continue;
                if (pl.dist > s_cfg.maxDist) continue;
                if (s_cfg.visCheck && !pl.vis) continue;

                double tx, ty, tz;
                BonePoint(pl, tx, ty, tz, s_in.camX, s_in.camY, s_in.camZ);
                if (s_cfg.predict && pl.hasVel && s_cfg.predMul > 0.f)
                {
                    const double dx0 = tx - s_in.camX, dy0 = ty - s_in.camY, dz0 = tz - s_in.camZ;
                    const double dist = std::sqrt(dx0*dx0 + dy0*dy0 + dz0*dz0);
                    const double tof = (dist / 15000.0) * s_cfg.predMul;
                    tx += pl.vx * tof; ty += pl.vy * tof; tz += pl.vz * tof;
                }

                const double dx = tx - s_in.camX, dy = ty - s_in.camY, dz = tz - s_in.camZ;
                const double depth = dx * fx + dy * fy + dz * fz;
                if (depth < 10.0) continue;
                const double tX = dx * rx + dy * ry + dz * rz;
                const double tY = dx * ux + dy * uy + dz * uz;
                const float sx = (float)(s_in.screenW / 2.0 + tX * focal / depth);
                const float sy2 = (float)(s_in.screenH / 2.0 - tY * focal / depth);

                const float ddx = sx - cx, ddy = sy2 - cyy;
                const float dist2 = ddx * ddx + ddy * ddy;
                if (dist2 > s_cfg.fovPx * s_cfg.fovPx) continue;

                const float score = std::sqrt(dist2) + pl.dist * 0.001f;
                if (score < bestScore)
                {
                    bestScore = score;
                    btX = tx; btY = ty; btZ = tz;
                    btSX = sx; btSY = sy2;
                    found = true;
                    s_lockPs = pl.ps;
                }
            }
        }
        if (found)
        {
            s_locked = true;
            s_lockX = btX; s_lockY = btY; s_lockZ = btZ;
            if (!s_wasLocked)
            {
                const double dx = btX - s_in.camX, dy = btY - s_in.camY, dz = btZ - s_in.camZ;
                Dbg("LOCK ps=0x%llX pos=(%.0f,%.0f,%.0f) dist=%.0fm bone=%d players=%d\n",
                    (unsigned long long)s_lockPs, btX, btY, btZ,
                    std::sqrt(dx*dx + dy*dy + dz*dz) / 100.0, s_cfg.bone, s_in.playerCount);
                ChannelReset();   // alvo novo: nada do "em voo"/realimentacao do anterior
            }
            s_noTargetStreak = 0;
        }
    }

    if (!found)
    {
        if (++s_noTargetStreak % 60 == 1)
            Dbg("sem alvo (players=%d, tecla ativa)\n", s_in.playerCount);
        s_active = false; s_tgtOnScreen = false;
        s_wasLocked = false;
        return;
    }
    s_wasLocked = true;

    {
        const double dx = btX - s_in.camX, dy = btY - s_in.camY, dz = btZ - s_in.camZ;
        const double depth = dx * fx + dy * fy + dz * fz;
        if (depth > 10.0)
        {
            const double tX = dx * rx + dy * ry + dz * rz;
            const double tY = dx * ux + dy * uy + dz * uz;
            btSX = (float)(s_in.screenW / 2.0 + tX * focal / depth);
            btSY = (float)(s_in.screenH / 2.0 - tY * focal / depth);
        }
    }

    const double ddx = btX - s_in.camX;
    const double ddy = btY - s_in.camY;
    const double ddz = btZ - s_in.camZ;
    const double horiz = sqrt(ddx * ddx + ddy * ddy);
    const double wantYaw = atan2(ddy, ddx) * 180.0 / 3.141592653589793;
    // SINAL DO PITCH: a base da camera (CamPrepare, usado pelo ESP) monta
    // Forward.Z = sin(pitch) — ou seja pitch+ = olhar para CIMA (convencao UE).
    // O codigo antigo usava -atan2 aqui e brigava com a propria projecao: cada
    // pacote vertical empurrava a mira para o lado oposto ao residual desenhado.
    const double wantPitch = atan2(ddz, horiz) * 180.0 / 3.141592653589793;

    const ULONGLONG now = GetTickCount64();

    // ── PENDENCIA: soma dos pacotes enviados ha menos de FLIGHT_MS ───────────
    // Sem isto o controlador soma em cima de uma camera atrasada e Overshoota
    // (a mira vibrando em torno do osso). Janela de tempo, nao acumulador:
    // ver Packet/s_flight acima — acumulador com ganho imperfeito cria vies.
    double penY = 0, penP = 0;
    FlightSum(now, penY, penP);
    const double grossY = Wrap180(wantYaw - curYaw);
    const double grossP = wantPitch - curPitch;
    // teto fisico: o "em voo" nunca pode valer mais que o erro bruto (senao uma
    // leitura congelada faz o controller achar que ja chegou).
    penY = std::clamp(penY, -std::fabs(grossY), std::fabs(grossY));
    penP = std::clamp(penP, -std::fabs(grossP), std::fabs(grossP));
    const double errYaw = Wrap180(grossY - penY);
    const double errPitch = grossP - penP;
    s_errSum += std::max(std::fabs(errYaw), std::fabs(errPitch)); s_errN++;

    const double gy = s_gainY;   // deg/count (signo incluido)
    const double gp = s_gainP;

    // Deadzone em ANGULO, amarrada ao ganho: menos de 1 conta nao gira a camera
    // (o jogo tem deadzone proprio) e ainda envenena a calibracao.
    const double dzY = std::max(0.05, 1.1 * std::fabs(gy));
    const double dzP = std::max(0.05, 1.1 * std::fabs(gp));

    // Teto do pacote: com ganho medido, limita em GRAUS (5/pacote = anti-flick).
    // Sem calibracao, limitar em graus seria chutar o tamanho do passo — ai o teto
    // e em CONTAS (40 ≈ no maximo ~6 graus mesmo num sens alto).
    const double burstDeg = 5.0;
    const int capY = s_gainOk ? std::max(1, (int)(burstDeg / std::fabs(gy))) : 40;
    const int capP = s_gainOk ? std::max(1, (int)(burstDeg / std::fabs(gp))) : 40;

    int mx = 0, my = 0;
    // Piso de progresso: nenhum erro acima da deadzone pode levar mais de
    // PK_CLOSE pacotes (~240 ms) para fechar. Com o smooth 19,5 do ini o passo
    // caia em 1 conta/pacote e os ultimos graus arrastavam ~1 s — medido ao vivo
    // 12/10: err=(0,60 / 2,76) com mouse=(1,-1) no osso errado. O piso NAO muda
    // o shape da aproximacao fina (erro pequeno => 1 conta de qualquer jeito),
    // só proibe a cauda lenta.
    constexpr double PK_CLOSE = 8.0;
    if (std::fabs(errYaw) >= dzY)
    {
        double c = errYaw / gy;
        if (std::fabs(c) < 1.0) c = (c > 0) ? 1.0 : -1.0;   // piso de 1 conta
        mx = (int)std::llround(c / (double)Clampf(s_cfg.smooth, 1.f, 20.f));
        // O fallback segue o sinal do CONTAS (err/ganho), nunca o do erro: com
        // ganho negativo (pitch: dy+ = olhar para baixo) os dois sao opostos, e
        // errar aqui empurrava a mira para longe do osso em cada pacote — foi
        // assim que o pitch travou em +1,18 grau de biais no selftest sens
        // MARVEL (mouse=(0,-2) com err=+0,98, depois (0,+2), oscilando).
        if (mx == 0) mx = (c > 0) ? 1 : -1;
        const int floorY = (int)std::ceil(std::fabs(errYaw) / std::fabs(gy) / PK_CLOSE);
        if (std::fabs(mx) < floorY) mx = (mx > 0 ? floorY : -floorY);
    }
    if (std::fabs(errPitch) >= dzP)
    {
        double c = errPitch / gp;
        if (std::fabs(c) < 1.0) c = (c > 0) ? 1.0 : -1.0;
        my = (int)std::llround(c / (double)Clampf(s_cfg.smooth, 1.f, 20.f));
        if (my == 0) my = (c > 0) ? 1 : -1;
        const int floorP = (int)std::ceil(std::fabs(errPitch) / std::fabs(gp) / PK_CLOSE);
        if (std::fabs(my) < floorP) my = (my > 0 ? floorP : -floorP);
    }

    // cadencia: pacotes mais rapidos que ~30ms chegam antes da camera responder e
    // so incham a fila do driver (medido no rage: 30ms = o ponto fluente).
    if ((mx != 0 || my != 0) && (now - s_pktT >= PKG_MS))
    {
        // REALIMENTACAO DE VELOCIDADE: quantos graus o alvo andou desde o ultimo
        // pacote. Um Puro-P precisa de ERRO PERMANENTE para gerar a velocidade do
        // alvo (erro = v*smooth/33 — medido no selftest: 0,49 graus com smooth 6 e
        // 1,2 grau com o smooth 19,5 do ini, ou seja mira no pescoco). Somando as
        // contas do deslocamento do alvo, o rastreamento fica sem atraso e o erro
        // que sobra e so o de partida.
        double ffY = 0, ffP = 0;
        if (s_wantPktOk)
        {
            ffY = std::clamp(Wrap180(wantYaw - s_wantYpkt), -3.0, 3.0);
            ffP = std::clamp(wantPitch - s_wantPpkt, -3.0, 3.0);
        }
        else { s_wantYpkt = wantYaw; s_wantPpkt = wantPitch; s_wantPktOk = true; }
        if (std::fabs(gy) > 1e-6) mx += (int)std::llround(ffY / gy);
        if (std::fabs(gp) > 1e-6) my += (int)std::llround(ffP / gp);
        mx = std::clamp(mx, -capY, capY);
        my = std::clamp(my, -capP, capP);
        s_wantYpkt = wantYaw; s_wantPpkt = wantPitch;

        if (mrv::comm::mouse_move(mx, my))
        {
            FlightPush((double)mx * gy, (double)my * gp, mx, my, now);
            s_calCX += mx; s_calCY += my;
            s_pediuY += (double)mx * gy; s_pediuP += (double)my * gp;
            s_pktN++;
        }
        s_pktT = now;
        s_dbgFrame++;
        if (s_dbgFrame < 60 || (s_dbgFrame % 6) == 0)
            Dbg("f=%d tgt=(%.0f,%.0f,%.0f) cam=(%.1f,%.1f,%.1f) cur=(%.2f,%.2f) want=(%.2f,%.2f) err=(%.2f,%.2f) ganho=(%.4f,%.4f) cal=%d mouse=(%d,%d) voo=(%.2f,%.2f)\n",
                s_dbgFrame, btX, btY, btZ, s_in.camX, s_in.camY, s_in.camZ,
                curYaw, curPitch, wantYaw, wantPitch, errYaw, errPitch,
                gy, gp, s_gainOk ? 1 : 0, mx, my, penY, penP);
    }

    s_active = true;
    s_tgtSX = btSX; s_tgtSY = btSY;
    s_tgtOnScreen = true;
}

void aimbot::tick()
{
    AimRun();
}

void aimbot::reset()
{
    s_active = false;
    s_tgtOnScreen = false;
    s_locked = false; s_lockPs = 0;
    ChannelReset(); s_pktT = 0; s_obsT = 0;
}

bool aimbot::isActive() { return s_active; }

bool aimbot::getTargetScreen(float& sx, float& sy)
{
    if (!s_tgtOnScreen) return false;
    sx = s_tgtSX; sy = s_tgtSY;
    return true;
}
namespace aimbot { uintptr_t s_lockPs = 0; }
