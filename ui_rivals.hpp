// ui_rivals.hpp — camada visual "Marvel Rivals" + engine de keybinds v2.
//
// Drop-in replacement do ui_premium.hpp: mesma superficie publica usada pelo
// main.cpp (DrawMenu, NewFrame, InitFonts, InstallHooks, RemoveHooks,
// PollBindAction, BindDefaults, MarkDirty, FlushDirty, g_tab, g_scroll,
// g_pendingBind, BIND_*).
//
// Decisoes de design (tema Marvel Rivals):
//  - geometria chanfrada (corte 45° nos cantos) em vez de canto arredondado:
//    é a silhueta do jogo E custa menos (poligono convexo de 8 pontos, sem
//    tesselacao de arco). Estetica e performance sao a mesma mudanca.
//  - tipografia caixa-alta com tracking, desenhada glifo a glifo.
//  - vermelho Marvel primario, ciano Vanguarda secundario, ouro de destaque;
//    verde/vermelho-claro/ouro apenas para semantica de estado.
//
// Regras duras desta camada:
//  - Keybind = HOOK GLOBAL + polling GetAsyncKeyState: funciona com o jogo em
//    foco, com outro app na frente e com IL maior que a nossa.
//  - AIM e TRIG nunca sao engolidos: o jogo precisa ver a tecla fisica.
//  - Nada mexe em cursor/clip/foreground (quem decide é o main.cpp) e nada
//    desenha fora da regiao do overlay.
//  - Strings de UI passam por TxtSp (glifo a glifo) -> rotulos ASCII. Dados do
//    jogo (nomes) vao sempre por Txt puro.
//  - Mods e modo de ativacao vivem aqui e sao persistidos em
//    marvel-esp.binds.ini; main.cpp nao precisa conhecer essas chaves.
#pragma once

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <array>
#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

namespace ui {

// ---------------------------------------------------------------------------
// tema + escala
// ---------------------------------------------------------------------------
struct Theme
{
    ImFont* display = nullptr;   // wordmark / titulos
    ImFont* text = nullptr;      // rotulos
    ImFont* bold = nullptr;      // enfase + cabecalhos
    ImFont* mono = nullptr;      // numeros, offsets
    ImFont* monoB = nullptr;     // keycaps
    float s = 1.f;
    float t = 0.f;
    float dt = 0.f;

    // Paleta do mockup: janela preta, cartao grafite, borda hairline e um unico
    // vermelho saturado. Ouro/ciano/verde existem so como cor de ESTADO.
    ImU32 bg       = IM_COL32(8, 8, 11, 250);
    ImU32 panel    = IM_COL32(13, 14, 18, 255);
    ImU32 panelHi  = IM_COL32(22, 24, 30, 255);
    ImU32 panelLo  = IM_COL32(10, 10, 14, 255);
    ImU32 edge     = IM_COL32(38, 41, 50, 255);
    ImU32 edgeHi   = IM_COL32(62, 67, 80, 255);
    ImU32 ink      = IM_COL32(238, 240, 246, 255);
    ImU32 dim      = IM_COL32(151, 157, 170, 255);
    ImU32 faint    = IM_COL32(92, 97, 111, 255);
    ImU32 red      = IM_COL32(237, 20, 62, 255);
    ImU32 redHi    = IM_COL32(255, 74, 106, 255);
    ImU32 cyan     = IM_COL32(60, 190, 230, 255);
    ImU32 gold     = IM_COL32(247, 197, 72, 255);
    ImU32 green    = IM_COL32(56, 214, 120, 255);
    ImU32 accent   = IM_COL32(237, 20, 62, 255);
    ImU32 accent2  = IM_COL32(60, 190, 230, 255);
    ImU32 good     = IM_COL32(56, 214, 120, 255);
    ImU32 bad      = IM_COL32(255, 84, 102, 255);
    ImU32 warn     = IM_COL32(247, 197, 72, 255);
    // raio padrao das cards e dos controles (o mockup e todo arredondado)
    float rad      = 10.f;
};

static Theme T;

}  // namespace ui

#define UPX(px) ((px) * ui::T.s)

namespace ui {

static inline float Clf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline float MaxF(float a, float b) { return a > b ? a : b; }
static inline float MinF(float a, float b) { return a < b ? a : b; }
static inline int Cli(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline ImU32 WithA(ImU32 c, float k)
{
    k = Clf(k, 0.f, 1.f);
    const ImU32 a = (ImU32)(((float)((c >> 24) & 0xFF)) * k);
    return (c & 0x00FFFFFFu) | (a << 24);
}

static inline ImU32 LerpC(ImU32 a, ImU32 b, float k)
{
    k = Clf(k, 0.f, 1.f);
    int ch[4];
    for (int i = 0; i < 4; ++i)
    {
        const int x = (int)((a >> (i * 8)) & 0xFF), y = (int)((b >> (i * 8)) & 0xFF);
        ch[i] = (int)((float)x + ((float)y - (float)x) * k);
    }
    return IM_COL32((unsigned)ch[0], (unsigned)ch[1], (unsigned)ch[2], (unsigned)ch[3]);
}

// ---------------------------------------------------------------------------
// geometria — retangulo arredondado em todo o menu. Os helpers guardam a
// assinatura antiga (cut + flags de canto) para nao reescrever os call sites:
// "cut" agora e o RAIO e os flags CH_* sao ignorados.
// ---------------------------------------------------------------------------
enum : unsigned { CH_TL = 1, CH_TR = 2, CH_BR = 4, CH_BL = 8 };
enum : unsigned { CH_DIAG = CH_TL | CH_BR, CH_DIAG2 = CH_TR | CH_BL, CH_ALL = 15, CH_NONE = 0 };

static inline void Round(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 fill, float r)
{
    if (fill >> 24) dl->AddRectFilled(a, b, fill, r);
}

static void Cham(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, unsigned, ImU32 fill)
{
    Round(dl, a, b, fill, c);
}

static void Cham(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, unsigned, ImU32 fill, ImU32 stroke, float sw = 1.f)
{
    Round(dl, a, b, fill, c);
    if (stroke >> 24) dl->AddRect(a, b, stroke, c, 0, sw);
}

// gradiente em faixas recortadas sobre o rounded (ImGui nao tem isso nativo)
static void ChamGrad(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, unsigned cut, ImU32 c0, ImU32 c1,
                     bool vertical, int slices = 3)
{
    if (slices < 1) return;
    const float span = vertical ? (b.y - a.y) : (b.x - a.x);
    if (span <= 0.f) return;
    if (slices == 1) { Cham(dl, a, b, c, cut, c0); return; }
    for (int i = 0; i < slices; ++i)
    {
        const float k0 = (float)i / slices, k1 = (float)(i + 1) / slices;
        if (vertical)
            dl->PushClipRect(ImVec2(a.x - 1.f, a.y + span * k0 - .6f), ImVec2(b.x + 1.f, a.y + span * k1 + .6f), true);
        else
            dl->PushClipRect(ImVec2(a.x + span * k0 - .6f, a.y - 1.f), ImVec2(a.x + span * k1 + .6f, b.y + 1.f), true);
        dl->AddRectFilled(a, b, LerpC(c0, c1, (k0 + k1) * .5f), c);
        dl->PopClipRect();
    }
}

static void ChamGradH(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 c0, ImU32 c1, int slices = 4)
{
    const float w = b.x - a.x;
    if (w <= 0.f || slices < 1) return;
    if (slices == 1) { dl->AddRectFilled(a, b, c0); return; }
    for (int i = 0; i < slices; ++i)
    {
        const float k0 = (float)i / slices, k1 = (float)(i + 1) / slices;
        dl->PushClipRect(ImVec2(a.x + w * k0 - .6f, a.y - 1.f), ImVec2(a.x + w * k1 + .6f, b.y + 1.f), true);
        dl->AddRectFilled(a, b, LerpC(c0, c1, (k0 + k1) * .5f));
        dl->PopClipRect();
    }
}

// motivo "///"
static void Slashes(ImDrawList* dl, ImVec2 br, float h, float gap, float w, ImU32 col, int n = 3)
{
    for (int i = 0; i < n; ++i)
    {
        const float x = br.x - (float)(n - i) * gap;
        dl->AddLine(ImVec2(x, br.y), ImVec2(x + h * .55f, br.y - h), col, w);
    }
}

// ---------------------------------------------------------------------------
// texto
// ---------------------------------------------------------------------------
static inline float TW(ImFont* f, float px, const char* s) { return f->CalcTextSizeA(px, 1e6f, 0.f, s).x; }

// Tabela de avanco por fonte. Cada rotulo com tracking do painel e medido 2x ou
// 3x por frame (a largura para centralizar e depois o avanco de cada letra) e o
// painel inteiro e redesenhado a 120 fps: somar CalcTextSizeA por caractere, a
// cada frame, era o custo que crescia com o numero de linhas abertas. A conta e
// a mesma — o que muda e que cada glifo e medido 1x por (fonte,tamanho) em vez
// de uma vez por frame por letra. Pixels identicos, medida em cache.
struct GlyphAdv
{
    float px = -1.f;
    std::array<float, 256> adv{};
};

static inline const GlyphAdv& AdvTab(ImFont* f, float px)
{
    static std::unordered_map<ImFont*, GlyphAdv> tabs;
    auto& e = tabs[f];
    if (e.px != px)
    {
        e.px = px;
        for (int c = 1; c < 256; ++c)
        {
            const char one[2] = { (char)c, 0 };
            e.adv[c] = f->CalcTextSizeA(px, 1e6f, 0.f, one, one + 1).x;
        }
        e.adv[0] = 0.f;
    }
    return e;
}

static float TWsp(ImFont* f, float px, const char* s, float tr)
{
    const GlyphAdv& g = AdvTab(f, px);
    float w = 0.f;
    for (const unsigned char* c = (const unsigned char*)s; *c; ++c) w += g.adv[*c] + tr;
    return w > tr ? w - tr : 0.f;
}

static void TxtSp(ImDrawList* dl, ImFont* f, float px, ImVec2 p, ImU32 col, const char* s, float tr)
{
    if (tr <= 0.f) { dl->AddText(f, px, p, col, s); return; }
    const GlyphAdv& g = AdvTab(f, px);
    float x = p.x;
    char one[2] = { 0, 0 };
    for (const char* c = s; *c; ++c)
    {
        one[0] = *c;
        dl->AddText(f, px, ImVec2(x, p.y), col, one);
        x += g.adv[(unsigned char)*c] + tr;
    }
}

static void TxtSpC(ImDrawList* dl, ImFont* f, float px, ImVec2 mid, ImU32 col, const char* s, float tr)
{
    const ImVec2 sz = f->CalcTextSizeA(px, 1e6f, 0.f, s);
    TxtSp(dl, f, px, ImVec2(mid.x - TWsp(f, px, s, tr) * .5f, mid.y - sz.y * .5f), col, s, tr);
}

static inline void Txt(ImDrawList* dl, ImFont* f, float px, ImVec2 p, ImU32 c, const char* s)
{
    dl->AddText(f, px, p, c, s);
}

static inline void TxtC(ImDrawList* dl, ImFont* f, float px, ImVec2 mid, ImU32 c, const char* s)
{
    const ImVec2 sz = f->CalcTextSizeA(px, 1e6f, 0.f, s);
    dl->AddText(f, px, ImVec2(mid.x - sz.x * .5f, mid.y - sz.y * .5f), c, s);
}

// zona clicavel desenhada a mao (o item submetido por ultimo fica com o mouse)
static bool Hit(const char* id, ImVec2 a, ImVec2 b)
{
    ImGui::SetCursorScreenPos(a);
    return ImGui::InvisibleButton(id, ImVec2(MaxF(b.x - a.x, 1.f), MaxF(b.y - a.y, 1.f)));
}

// ---------------------------------------------------------------------------
// animacao de hover — tabela enderehada por hash (varredura O(1))
// ---------------------------------------------------------------------------
struct AnimSlot { ImGuiID id = 0; float v = 0.f; };
static AnimSlot g_anims[128];

static float AnimTo(ImGuiID id, float target)
{
    const float k = Clf(T.dt * 15.f, 0.f, 1.f);
    const unsigned h0 = (unsigned)(((ImU32)id * 2654435761u) >> 25u) & 127u;
    for (unsigned step = 0; step < 10u; ++step)
    {
        const unsigned i = (h0 + step) & 127u;
        if (g_anims[i].id == id) { g_anims[i].v += (target - g_anims[i].v) * k; return g_anims[i].v; }
        if (g_anims[i].id == 0) { g_anims[i].id = id; g_anims[i].v = target; return target; }
    }
    unsigned slot = h0;
    float lowest = 1e9f;
    for (unsigned step = 0; step < 10u; ++step)
    {
        const unsigned i = (h0 + step) & 127u;
        if (g_anims[i].v < lowest) { lowest = g_anims[i].v; slot = i; }
    }
    g_anims[slot].id = id;
    g_anims[slot].v = target;
    return target;
}

// ---------------------------------------------------------------------------
// widgets
// ---------------------------------------------------------------------------
static void WindowFrame(ImDrawList* dl, ImVec2 o, ImVec2 B, float cut, ImU32 accent)
{
    dl->PushClipRectFullScreen();
    for (int i = 4; i >= 1; --i)   // 4 camadas bastam; as 9 antigas eram custo puro
        Cham(dl, ImVec2(o.x - UPX(4.f) * (float)i, o.y - UPX(4.f) * (float)i + UPX(5.f)),
             ImVec2(B.x + UPX(4.f) * (float)i, B.y + UPX(4.f) * (float)i + UPX(5.f)),
             cut * (1.f + (float)i * .2f), CH_ALL, IM_COL32(0, 0, 0, 16));
    dl->PopClipRect();
    dl->AddRect(ImVec2(o.x - .5f, o.y - .5f), ImVec2(B.x + .5f, B.y + .5f), WithA(accent, 52), cut + .5f, 0, 1.f);
    // colchetes do mockup: a moldura e vermelha nos dois cantos diagonais
    const float bl = UPX(44.f), bw = UPX(2.2f);
    const ImU32 br = WithA(accent, .95f);
    dl->AddLine(ImVec2(o.x + cut, o.y - .5f), ImVec2(o.x + cut + bl, o.y - .5f), br, bw);
    dl->AddLine(ImVec2(o.x - .5f, o.y + cut), ImVec2(o.x - .5f, o.y + cut + bl), br, bw);
    dl->AddLine(ImVec2(B.x - cut - bl, B.y + .5f), ImVec2(B.x - cut, B.y + .5f), br, bw);
    dl->AddLine(ImVec2(B.x + .5f, B.y - cut - bl), ImVec2(B.x + .5f, B.y - cut), br, bw);
}

static float ChipHalfW(const char* s, bool tick = true)
{
    const float tw = TWsp(T.bold, UPX(10.f), s, UPX(.9f));
    return (tw + (tick ? UPX(16.f) : UPX(9.f)) + UPX(9.f)) * .5f;
}

static void Chip(ImDrawList* dl, ImVec2 mid, const char* s, ImU32 col, bool tick = true)
{
    const float px = UPX(10.f), tr = UPX(.9f);
    const float th = T.bold->CalcTextSizeA(px, 1e6f, 0.f, s).y;
    const float padL = tick ? UPX(18.f) : UPX(9.f);
    const float hw = ChipHalfW(s, tick);
    const ImVec2 a(mid.x - hw, mid.y - UPX(10.f)), b(mid.x + hw, mid.y + UPX(10.f));
    const float r = (b.y - a.y) * .5f;
    Cham(dl, a, b, r, CH_ALL, WithA(col, .14f), WithA(col, .55f));
    if (tick) dl->AddCircleFilled(ImVec2(a.x + UPX(10.f), mid.y), UPX(2.6f), col, 10);
    TxtSp(dl, T.bold, px, ImVec2(a.x + padL, mid.y - th * .5f - UPX(.5f)), LerpC(col, T.ink, .4f), s, tr);
}

// pill do mockup: trilha arredondada vermelha + cursor branco que desliza
static void ToggleSw(ImDrawList* dl, ImVec2 p, bool on, float hov)
{
    const ImVec2 b(p.x + UPX(38.f), p.y + UPX(20.f));
    const float r = (b.y - p.y) * .5f;
    if (on && hov > .01f)
        Cham(dl, ImVec2(p.x - UPX(4.f), p.y - UPX(4.f)), ImVec2(b.x + UPX(4.f), b.y + UPX(4.f)),
             r + UPX(4.f), CH_ALL, WithA(T.accent, .20f * hov));
    ChamGrad(dl, p, b, r, CH_ALL, on ? LerpC(T.accent, T.ink, .08f) : T.panelHi,
             on ? LerpC(T.accent, T.bg, .22f) : T.panelLo, true, 2);
    dl->AddRect(p, b, on ? WithA(T.accent, .95f) : WithA(T.edgeHi, .75f + .25f * hov), r, 0, 1.f);
    const float kr = UPX(6.5f), kIn = UPX(3.5f);
    const float kx = on ? b.x - kIn - kr : p.x + kIn + kr;
    const ImVec2 kc(kx, (p.y + b.y) * .5f);
    dl->AddCircleFilled(kc, kr, IM_COL32(255, 255, 255, on ? 250 : 196), 18);
    if (on) dl->AddCircle(kc, kr + .6f, WithA(T.bg, .30f), 18, 1.f);
}

static ImVec2 KeyCapSize(const char* s)
{
    return ImVec2(TW(T.monoB, UPX(11.f), s) + UPX(18.f), UPX(23.f));
}

// desenhado pelo canto inferior-direito: a linha continua alinhada quando o nome
// da tecla muda de tamanho
static void KeyCap(ImDrawList* dl, ImVec2 br, ImVec2 sz, const char* s, bool hot, bool wait)
{
    const ImVec2 a(br.x - sz.x, br.y - sz.y);
    const float cut = UPX(6.f);
    Cham(dl, a, br, cut, CH_ALL, hot ? T.panelHi : WithA(T.panelLo, .94f),
         hot ? WithA(T.accent, .95f) : WithA(T.edge, .95f));
    if (hot) dl->AddRectFilled(ImVec2(a.x + cut, a.y), ImVec2(br.x - cut, a.y + UPX(2.f)), T.accent, 1.f);
    if (wait)
    {
        const float pulse = .45f + .55f * (0.5f + 0.5f * sinf(T.t * 5.5f));
        Cham(dl, ImVec2(a.x - 2.f, a.y - 2.f), ImVec2(br.x + 2.f, br.y + 2.f), cut + 2.f, CH_ALL,
             IM_COL32(0, 0, 0, 0), WithA(T.accent, .85f * pulse), 1.4f);
    }
    TxtC(dl, T.monoB, UPX(11.f), ImVec2((a.x + br.x) * .5f, (a.y + br.y) * .5f - UPX(.5f)),
         hot ? T.ink : (wait ? T.accent : T.dim), s);
}

static bool PremiumBtn(ImDrawList* dl, const char* id, ImVec2 a, ImVec2 b, const char* label, bool primary)
{
    const bool clicked = Hit(id, a, b);
    const float hov = AnimTo(ImGui::GetID(id), ImGui::IsItemHovered() ? 1.f : 0.f);
    const float dy = ImGui::IsItemActive() ? UPX(1.f) : 0.f;
    const ImVec2 A(a.x, a.y + dy), B(b.x, b.y + dy);
    const float cut = UPX(6.f), tr = UPX(1.1f), px = UPX(12.f);
    const float lw = TWsp(T.bold, px, label, tr);
    if (primary)
    {
        if (hov > .01f)
            Cham(dl, ImVec2(A.x - UPX(3.f), A.y - UPX(3.f)), ImVec2(B.x + UPX(3.f), B.y + UPX(3.f)),
                 cut + UPX(3.f), CH_ALL, WithA(T.accent, .16f * hov));
        ChamGrad(dl, A, B, cut, CH_ALL, LerpC(T.accent, T.ink, .06f + .10f * hov),
                 LerpC(T.accent, T.bg, .46f - .12f * hov), true, 3);
        TxtSp(dl, T.bold, px, ImVec2((A.x + B.x) * .5f - lw * .5f, (A.y + B.y) * .5f - UPX(8.f)),
              IM_COL32(12, 6, 10, 255), label, tr);
    }
    else
    {
        ChamGrad(dl, A, B, cut, CH_ALL, LerpC(T.panelHi, T.ink, .03f + .05f * hov), T.panel, true, 2);
        dl->AddRect(A, B, WithA(T.edge, .9f + .1f * hov), cut, 0, 1.f);
        TxtSp(dl, T.bold, px, ImVec2((A.x + B.x) * .5f - lw * .5f, (A.y + B.y) * .5f - UPX(8.f)),
              LerpC(T.dim, T.ink, .25f + .75f * hov), label, tr);
    }
    return clicked;
}

static bool SliderDrag(ImDrawList* dl, const char* id, ImVec2 a, ImVec2 b, float* v, float lo, float hi,
                       const char* fmt, bool* outChanged, float txr = -1.f)
{
    *outChanged = false;
    Hit(id, ImVec2(a.x, a.y - UPX(7.f)), ImVec2(b.x, b.y + UPX(7.f)));
    const bool hov = ImGui::IsItemHovered();
    const float hv = AnimTo(ImGui::GetID(id), hov ? 1.f : 0.f);
    float val = *v;
    if (ImGui::IsItemActive())
    {
        const float k = Clf((ImGui::GetMousePos().x - a.x) / MaxF(b.x - a.x, 1.f), 0.f, 1.f);
        val = lo + (hi - lo) * k;
    }
    if (hov && ImGui::GetIO().MouseWheel != 0.f)
        val = Clf(val + (ImGui::GetIO().MouseWheel > 0.f ? (hi - lo) / 40.f : -(hi - lo) / 40.f), lo, hi);
    const float k = Clf((val - lo) / MaxF(hi - lo, 1e-6f), 0.f, 1.f);
    const float cy = (a.y + b.y) * .5f, th = UPX(4.f);
    const ImVec2 t0(a.x, cy - th * .5f), t1(b.x, cy + th * .5f);
    const float tr_ = th * .5f;
    dl->AddRectFilled(t0, t1, WithA(T.panelHi, .95f), tr_);
    dl->AddRect(t0, t1, WithA(T.edge, .8f), tr_, 0, 1.f);
    const float fx = t0.x + (t1.x - t0.x) * k;
    if (fx > t0.x + th) dl->AddRectFilled(t0, ImVec2(fx, t1.y), T.red, tr_);
    // cursor: bolinha branca com halo vermelho, como no mockup
    const float kr = UPX(6.5f) + UPX(1.5f) * hv;
    const ImVec2 kc(fx, cy);
    if (hv > .01f) dl->AddCircleFilled(kc, kr + UPX(3.5f), WithA(T.red, .18f * hv), 20);
    dl->AddCircleFilled(kc, kr, IM_COL32(250, 250, 253, 255), 20);
    dl->AddCircle(kc, kr, WithA(T.red, .9f), 20, 1.2f);

    char txt[32];
    snprintf(txt, sizeof(txt), fmt, val);
    const float tw = TW(T.mono, UPX(11.f), txt);
    if (hov || ImGui::IsItemActive())
    {
        const ImVec2 ba(fx - tw * .5f - UPX(7.f), t0.y - UPX(19.f)), bb(fx + tw * .5f + UPX(7.f), t0.y - UPX(4.f));
        Cham(dl, ba, bb, UPX(5.f), CH_ALL, WithA(T.panelHi, .97f), WithA(T.accent, .7f));
        TxtC(dl, T.mono, UPX(11.f), ImVec2((ba.x + bb.x) * .5f, (ba.y + bb.y) * .5f - UPX(.5f)), T.ink, txt);
    }
    else
    {
        Txt(dl, T.mono, UPX(11.f), ImVec2((txr > 0.f ? txr : b.x) - tw, t1.y + UPX(1.f)), T.faint, txt);
    }
    if (val != *v) { *v = val; *outChanged = true; }
    return *outChanged;
}

static int Segmented(ImDrawList* dl, const char* id, ImVec2 a, ImVec2 b, const char* const* opts, int n, int cur,
                     ImU32 col)
{
    int out = cur;
    const bool hov = ImGui::IsMouseHoveringRect(a, b);
    const float cut = UPX(6.f), tr = UPX(.6f), px = UPX(11.5f);
    Cham(dl, a, b, cut, CH_ALL, WithA(T.bg, .92f), WithA(hov ? T.edgeHi : T.edge, .9f));
    const float cw = (b.x - a.x) / (float)n;
    // o id da LINHA entra na pilha: sem isto boxmode/snapfrom/snappro/aimbone
    // geram os MESMOS ImGuiID (PushID(0..n) + "##seg" sobre a mesma seed da
    // janela) e o ActiveId/HoveredId de uma linha engole o clique da outra.
    ImGui::PushID(id);
    for (int i = 0; i < n; ++i)
    {
        const ImVec2 ca(a.x + cw * (float)i + 1.5f, a.y + 1.5f), cb(ca.x + cw - 3.f, b.y - 1.5f);
        ImGui::PushID(i);
        const bool click = Hit("##seg", ca, cb);
        ImGui::PopID();
        if (click) out = i;
        if (i == cur)
        {
            ChamGrad(dl, ca, cb, UPX(4.f), CH_ALL, LerpC(col, T.ink, .12f), LerpC(col, T.bg, .42f), true, 2);
            dl->AddRectFilled(ImVec2(ca.x, cb.y - UPX(2.f)), ImVec2(cb.x, cb.y), col, 1.f);
        }
        if (i) dl->AddLine(ImVec2(ca.x - 1.5f, a.y + UPX(4.f)), ImVec2(ca.x - 1.5f, b.y - UPX(4.f)), WithA(T.edge, .7f), 1.f);
        ImFont* f = i == cur ? T.bold : T.text;
        TxtSp(dl, f, px, ImVec2((ca.x + cb.x) * .5f - TWsp(f, px, opts[i], tr) * .5f, (ca.y + cb.y) * .5f - UPX(7.5f)),
              i == cur ? IM_COL32(12, 6, 10, 255) : T.dim, opts[i], tr);
    }
    ImGui::PopID();
    return out;
}

static void Meter(ImDrawList* dl, ImVec2 a, ImVec2 b, float k, ImU32 col)
{
    k = Clf(k, 0.f, 1.f);
    const float r = (b.y - a.y) * .5f;
    Cham(dl, a, b, r, CH_ALL, WithA(T.bg, .9f), WithA(T.edge, .7f));
    if (k > .002f)
        ChamGradH(dl, a, ImVec2(a.x + (b.x - a.x) * k, b.y), col, LerpC(col, T.ink, .35f), 3);
}

// ---------------------------------------------------------------------------
// glifos das abas (coordenadas -.5..+.5 vezes o tamanho)
// ---------------------------------------------------------------------------
static void TabGlyph(ImDrawList* dl, int tab, ImVec2 c, float s, ImU32 col)
{
    auto P = [&](float x, float y) { return ImVec2(c.x + x * s, c.y + y * s); };
    const float w = s * .09f;
    switch (tab)
    {
    case 0:  // ESP: olho chanfrado com pupila
        dl->AddLine(P(-.46f, 0.f), P(-.16f, -.28f), col, w);
        dl->AddLine(P(-.16f, -.28f), P(.16f, -.28f), col, w);
        dl->AddLine(P(.16f, -.28f), P(.46f, 0.f), col, w);
        dl->AddLine(P(.46f, 0.f), P(.16f, .28f), col, w);
        dl->AddLine(P(.16f, .28f), P(-.16f, .28f), col, w);
        dl->AddLine(P(-.16f, .28f), P(-.46f, 0.f), col, w);
        dl->AddCircleFilled(P(0.f, 0.f), s * .14f, col, 14);
        break;
    case 1:  // aparencia: paleta
        Cham(dl, P(-.44f, -.36f), P(.04f, .04f), s * .12f, CH_DIAG, IM_COL32(0, 0, 0, 0), col, w * .8f);
        dl->AddRectFilled(P(-.30f, -.22f), P(-.12f, -.04f), col, 1.f);
        dl->AddLine(P(.16f, -.36f), P(.44f, -.08f), col, w * 1.3f);
        dl->AddLine(P(-.40f, .30f), P(.40f, .30f), col, w * .8f);
        dl->AddLine(P(-.40f, .12f), P(.10f, .12f), col, w * .8f);
        break;
    case 2:  // dados: ficha de playerstate
        Cham(dl, P(-.46f, -.44f), P(.46f, .44f), s * .12f, CH_DIAG, IM_COL32(0, 0, 0, 0), col, w * .7f);
        dl->AddLine(P(-.42f, -.30f), P(.42f, -.30f), col, w);
        dl->AddLine(P(-.42f, -.06f), P(.20f, -.06f), col, w * .8f);
        dl->AddLine(P(-.42f, .18f), P(.36f, .18f), col, w * .8f);
        break;
    case 3:  // mira: crosshair
        dl->AddLine(P(-.42f, 0.f), P(-.14f, 0.f), col, w);
        dl->AddLine(P(.14f, 0.f), P(.42f, 0.f), col, w);
        dl->AddLine(P(0.f, -.42f), P(0.f, -.14f), col, w);
        dl->AddLine(P(0.f, .14f), P(0.f, .42f), col, w);
        dl->AddCircle(P(0.f, 0.f), s * .30f, col, 20, w * .7f);
        break;
    case 4:  // gatilho: projectile + trilho
        dl->AddLine(P(-.46f, .26f), P(.30f, .26f), col, w * .8f);
        Cham(dl, P(-.06f, -.36f), P(.16f, .10f), s * .10f, CH_TL | CH_TR, col);
        dl->AddLine(P(-.30f, -.10f), P(-.30f, .18f), col, w);
        dl->AddLine(P(-.44f, .04f), P(-.16f, .04f), col, w);
        break;
    case 5:  // atalhos: keycap
        Cham(dl, P(-.42f, -.24f), P(.42f, .30f), s * .10f, CH_DIAG, IM_COL32(0, 0, 0, 0), col, w * .8f);
        dl->AddRect(P(-.22f, -.06f), P(.22f, .14f), col, s * .05f, 0, w * .7f);
        dl->AddLine(P(-.30f, -.38f), P(.30f, -.38f), col, w);
        break;
    default:  // status: pulso
        dl->AddLine(P(-.46f, .06f), P(-.22f, .06f), col, w);
        dl->AddLine(P(-.22f, .06f), P(-.08f, -.28f), col, w);
        dl->AddLine(P(-.08f, -.28f), P(.06f, .22f), col, w);
        dl->AddLine(P(.06f, .22f), P(.20f, -.06f), col, w);
        dl->AddLine(P(.20f, -.06f), P(.46f, -.06f), col, w);
        break;
    }
}

// ---------------------------------------------------------------------------
// emblema do menu: placa escura + "R" geometrico em vermelho montado com as
// mesmas linhas do resto do tema (nada de bitmap externo)
// ---------------------------------------------------------------------------
static void RivalsMark(ImDrawList* dl, ImVec2 a, ImVec2 b, float cut)
{
    Cham(dl, a, b, cut, CH_ALL, WithA(T.panelLo, .92f), WithA(T.red, .55f));
    ChamGrad(dl, ImVec2(a.x, a.y), ImVec2(b.x, a.y + (b.y - a.y) * .34f), cut, CH_ALL,
             WithA(T.red, .22f), IM_COL32(0, 0, 0, 0), true, 2);

    const float S = MinF(b.x - a.x, b.y - a.y);
    const float gw = S * .48f, gh = S * .58f;
    const float gx = a.x + (S - gw) * .54f, gy = a.y + (S - gh) * .5f;
    auto X = [&](float n) { return gx + n * gw; };
    auto Y = [&](float n) { return gy + n * gh; };
    const ImU32 ink = T.red;
    Cham(dl, ImVec2(X(0.f), Y(0.f)), ImVec2(X(.26f), Y(1.f)), S * .05f, CH_BL, ink);
    Cham(dl, ImVec2(X(.26f), Y(0.f)), ImVec2(X(1.f), Y(.60f)), S * .10f, CH_TR, ink);
    dl->AddRectFilled(ImVec2(X(.26f), Y(.17f)), ImVec2(X(.72f), Y(.42f)), T.bg);
    dl->AddLine(ImVec2(X(.44f), Y(.62f)), ImVec2(X(.97f), Y(1.f)), ink, S * .12f);
}

// ---------------------------------------------------------------------------
// keybinds v2: tabela, modificadores, modo de ativacao, hooks, conflitos
// ---------------------------------------------------------------------------
enum BindId
{
    BIND_MENU = 0,
    BIND_AIM,      // tecla do aimbot (NUNCA engolida — o jogo precisa dela)
    BIND_TRIG,     // tecla do triggerbot (NUNCA engolida)
    BIND_ESP,
    BIND_HUD,
    BIND_EXIT,
    BIND_COUNT
};

enum : int { KB_MOD_CTRL = 1, KB_MOD_SHIFT = 2, KB_MOD_ALT = 4 };
enum : int { ACT_HOLD = 0, ACT_TOGGLE = 1, ACT_ALWAYS = 2, ACT_COUNT = 3 };
enum : int { GRP_INTERFACE = 0, GRP_COMBATE, GRP_VISUAL, GRP_COUNT };

struct Bind
{
    const char* id;
    const char* label;
    const char* hint;
    int* vk;          // aponta para g_cfg (main.cpp é dono da tecla)
    int def;
    int group;
    bool gate;        // true = porta continua (aim/trig): tem modo de ativacao
    bool clearable;   // false = nunca pode ficar sem tecla (menu/exit)
};

}  // namespace ui

static ui::Bind g_bindTable[ui::BIND_COUNT] = {
    { "menu", "Open / close menu",  "control panel",   nullptr, VK_INSERT, ui::GRP_INTERFACE, false, false },
    { "aim",  "Aimbot key",         "hold gate",       nullptr, 0x05,      ui::GRP_COMBATE,   true,  true  },
    { "trig", "Trigger key",        "no key = aim",    nullptr, 0,         ui::GRP_COMBATE,   true,  true  },
    { "esp",  "Toggle ESP",         "hides the draws", nullptr, VK_F1,     ui::GRP_VISUAL,    false, true  },
    { "hud",  "Toggle HUD",         "corner bar",      nullptr, VK_F2,     ui::GRP_VISUAL,    false, true  },
    { "exit", "Exit the ESP",       "closes overlay",  nullptr, VK_END,    ui::GRP_INTERFACE, false, false },
};

namespace ui {

static const char* kGroupName[GRP_COUNT] = { "INTERFACE", "COMBAT", "VISUAL" };
static const char* kModName[8] = { "", "CTRL", "SHIFT", "CTRL+SHIFT", "ALT", "CTRL+ALT", "SHIFT+ALT", "CTRL+SHIFT+ALT" };
// mods e modo vivem AQUI (main.cpp nao conhece essas chaves)
static int g_bindMods[BIND_COUNT] = { 0, 0, 0, 0, 0, 0 };
static int g_bindMode[BIND_COUNT] = { ACT_HOLD, ACT_HOLD, ACT_HOLD, ACT_HOLD, ACT_HOLD, ACT_HOLD };
static bool g_latched[BIND_COUNT] = { false, false, false, false, false, false };
static bool g_clash[BIND_COUNT] = { false, false, false, false, false, false };
static const char* kBindFile = "marvel-esp.binds.ini";
static bool g_bindDirty = false;

static int g_events[64];              // fila de bordas de descida (vk + 1)
static DWORD g_evTick[64];
static int g_evHead = 0, g_evTail = 0;
static bool g_keysDown[256];
static HHOOK g_kbHook = nullptr, g_msHook = nullptr;
static int g_pendingBind = -1;
static DWORD g_captureT0 = 0;
static DWORD g_lastFire[BIND_COUNT] = { 0, 0, 0, 0, 0, 0 };
static char g_bindConflict[200];
static char g_toast[200];
static DWORD g_toastUntil = 0;
static int g_kbHookHits = 0, g_fallbackHits = 0;
static bool g_cfgDirty = false;
static DWORD g_saveDue = 0;
static float g_fps = 0.f;
static float g_menuMs = 0.f;          // custo do painel nesta aba (telemetria)
static int g_menuCmds = 0, g_menuVtx = 0;

static const DWORD kDebounceMs = 120;
static const DWORD kCaptureMs = 6000;

static void Toast(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_toast, sizeof(g_toast), fmt, ap);
    va_end(ap);
    g_toastUntil = GetTickCount() + 4200;
}

static void MarkDirty()
{
    g_cfgDirty = true;
    g_saveDue = GetTickCount() + 350;
}

static void MarkBindDirty()
{
    g_bindDirty = true;
    g_saveDue = GetTickCount() + 350;
}

static void SaveBindsFile()
{
    FILE* f = nullptr;
    fopen_s(&f, kBindFile, "w");
    if (!f) return;
    fprintf(f, "# mods: 1=CTRL 2=SHIFT 4=ALT | modo: 0=segurar 1=alternar 2=sempre\n");
    for (int i = 0; i < BIND_COUNT; ++i)
        fprintf(f, "%s=%d,%d\n", g_bindTable[i].id, g_bindMods[i], g_bindMode[i]);
    fclose(f);
}

static void LoadBindsFile()
{
    FILE* f = nullptr;
    fopen_s(&f, kBindFile, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f))
    {
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char* k = line;
        while (*k == ' ' || *k == '\t') ++k;
        int m = 0, mode = 0;
        if (sscanf(eq + 1, "%d,%d", &m, &mode) != 2) continue;
        for (int i = 0; i < BIND_COUNT; ++i)
        {
            if (!strcmp(k, g_bindTable[i].id))
            {
                g_bindMods[i] = m & (KB_MOD_CTRL | KB_MOD_SHIFT | KB_MOD_ALT);
                g_bindMode[i] = (mode >= 0 && mode < ACT_COUNT) ? mode : ACT_HOLD;
                break;
            }
        }
    }
    fclose(f);
}

// salva no maximo uma vez a cada 350 ms de quietude — slider arrastado nao
// pode abrir o arquivo por frame
static void FlushDirty()
{
    if (!g_cfgDirty && !g_bindDirty) return;
    if ((long)(GetTickCount() - g_saveDue) < 0) return;
    if (g_cfgDirty) { g_cfgDirty = false; SaveCfg(); }
    if (g_bindDirty) { g_bindDirty = false; SaveBindsFile(); }
}

static void VkNameBuf(int vk, char* out, int cap)
{
    out[0] = 0;
    if (vk <= 0) { snprintf(out, cap, "-"); return; }
    if (vk >= VK_F1 && vk <= VK_F24) { snprintf(out, cap, "F%d", vk - VK_F1 + 1); return; }
    if (vk >= 'A' && vk <= 'Z') { snprintf(out, cap, "%c", (char)vk); return; }
    if (vk >= '0' && vk <= '9') { snprintf(out, cap, "%c", (char)vk); return; }
    switch (vk)
    {
    case VK_LBUTTON:   snprintf(out, cap, "MOUSE1"); return;
    case VK_RBUTTON:   snprintf(out, cap, "MOUSE2"); return;
    case VK_MBUTTON:   snprintf(out, cap, "MOUSE3"); return;
    case VK_XBUTTON1:  snprintf(out, cap, "MOUSE4"); return;
    case VK_XBUTTON2:  snprintf(out, cap, "MOUSE5"); return;
    case VK_BACK:      snprintf(out, cap, "BACKSPACE"); return;
    case VK_TAB:       snprintf(out, cap, "TAB"); return;
    case VK_RETURN:    snprintf(out, cap, "ENTER"); return;
    case VK_SHIFT:     snprintf(out, cap, "SHIFT"); return;
    case VK_CONTROL:   snprintf(out, cap, "CTRL"); return;
    case VK_MENU:      snprintf(out, cap, "ALT"); return;
    case VK_PAUSE:     snprintf(out, cap, "PAUSE"); return;
    case VK_CAPITAL:   snprintf(out, cap, "CAPS"); return;
    case VK_ESCAPE:    snprintf(out, cap, "ESC"); return;
    case VK_SPACE:     snprintf(out, cap, "SPACE"); return;
    case VK_PRIOR:     snprintf(out, cap, "PGUP"); return;
    case VK_NEXT:      snprintf(out, cap, "PGDN"); return;
    case VK_END:       snprintf(out, cap, "END"); return;
    case VK_HOME:      snprintf(out, cap, "HOME"); return;
    case VK_LEFT:      snprintf(out, cap, "LEFT"); return;
    case VK_UP:        snprintf(out, cap, "UP"); return;
    case VK_RIGHT:     snprintf(out, cap, "RIGHT"); return;
    case VK_DOWN:      snprintf(out, cap, "DOWN"); return;
    case VK_SNAPSHOT:  snprintf(out, cap, "PRINT"); return;
    case VK_INSERT:    snprintf(out, cap, "INSERT"); return;
    case VK_DELETE:    snprintf(out, cap, "DELETE"); return;
    case VK_HELP:      snprintf(out, cap, "HELP"); return;
    case VK_NUMPAD0:   snprintf(out, cap, "NUM0"); return;
    case VK_NUMPAD1:   snprintf(out, cap, "NUM1"); return;
    case VK_NUMPAD2:   snprintf(out, cap, "NUM2"); return;
    case VK_NUMPAD3:   snprintf(out, cap, "NUM3"); return;
    case VK_NUMPAD4:   snprintf(out, cap, "NUM4"); return;
    case VK_NUMPAD5:   snprintf(out, cap, "NUM5"); return;
    case VK_NUMPAD6:   snprintf(out, cap, "NUM6"); return;
    case VK_NUMPAD7:   snprintf(out, cap, "NUM7"); return;
    case VK_NUMPAD8:   snprintf(out, cap, "NUM8"); return;
    case VK_NUMPAD9:   snprintf(out, cap, "NUM9"); return;
    case VK_MULTIPLY:  snprintf(out, cap, "ASTERISK"); return;
    case VK_ADD:       snprintf(out, cap, "PLUS"); return;
    case VK_SUBTRACT:  snprintf(out, cap, "MINUS"); return;
    case VK_DECIMAL:   snprintf(out, cap, "PERIOD"); return;
    case VK_DIVIDE:    snprintf(out, cap, "SLASH"); return;
    case VK_LWIN:      snprintf(out, cap, "WIN"); return;
    case VK_RWIN:      snprintf(out, cap, "WIN-R"); return;
    case VK_APPS:      snprintf(out, cap, "APPS"); return;
    case VK_NUMLOCK:   snprintf(out, cap, "NUMLOCK"); return;
    case VK_SCROLL:    snprintf(out, cap, "SCROLL"); return;
    case VK_LSHIFT:    snprintf(out, cap, "LSHIFT"); return;
    case VK_RSHIFT:    snprintf(out, cap, "RSHIFT"); return;
    case VK_LCONTROL:  snprintf(out, cap, "LCTRL"); return;
    case VK_RCONTROL:  snprintf(out, cap, "RCTRL"); return;
    case VK_LMENU:     snprintf(out, cap, "LALT"); return;
    case VK_RMENU:     snprintf(out, cap, "RALT"); return;
    case VK_OEM_1:     snprintf(out, cap, "SEMICOLON"); return;
    case VK_OEM_PLUS:  snprintf(out, cap, "PLUS"); return;
    case VK_OEM_COMMA: snprintf(out, cap, "COMMA"); return;
    case VK_OEM_MINUS: snprintf(out, cap, "MINUS"); return;
    case VK_OEM_PERIOD:snprintf(out, cap, "PERIOD"); return;
    case VK_OEM_2:     snprintf(out, cap, "SLASH"); return;
    case VK_OEM_3:     snprintf(out, cap, "GRAVE"); return;
    case VK_OEM_4:     snprintf(out, cap, "LBRACKET"); return;
    case VK_OEM_5:     snprintf(out, cap, "BSLASH"); return;
    case VK_OEM_6:     snprintf(out, cap, "RBRACKET"); return;
    case VK_OEM_7:     snprintf(out, cap, "QUOTE"); return;
    default: break;
    }
    WORD ch = 0;
    BYTE ks[256] = {};
    GetKeyboardState(ks);
    const UINT scan = (UINT)MapVirtualKeyA((UINT)vk, 0);
    if (ToAscii((UINT)vk, scan, ks, &ch, 0) == 1 && ch >= 32 && ch < 127)
        snprintf(out, cap, "%c", (char)ch);
    else
        snprintf(out, cap, "VK%02X", vk);
}

// rotulo curto para o keycap: so a tecla (os mods viram chips ao lado)
static void BindKeyBuf(int i, char* out, int cap)
{
    const Bind& b = g_bindTable[i];
    if (b.vk && *b.vk > 0) VkNameBuf(*b.vk, out, cap);
    else if (i == BIND_TRIG) snprintf(out, cap, "segue a mira");
    else snprintf(out, cap, "no key");
}

// rotulo completo ("CTRL+SHIFT+MOUSE5"), sem nenhuma alocacao
static void BindFullBuf(int i, char* out, int cap)
{
    char key[32];
    BindKeyBuf(i, key, sizeof(key));
    const char* m = kModName[g_bindMods[i] & 7];
    if (m[0]) snprintf(out, cap, "%s+%s", m, key);
    else snprintf(out, cap, "%s", key);
}

static std::string BindName(int vk)
{
    char b[32];
    VkNameBuf(vk, b, sizeof(b));
    return std::string(b);
}

static inline bool RawDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// mods pressionados agora; exceptVk ignora a propria tecla principal
static int HeldMods(int exceptVk)
{
    int m = 0;
    if (RawDown(VK_CONTROL) && exceptVk != VK_LCONTROL && exceptVk != VK_RCONTROL) m |= KB_MOD_CTRL;
    if (RawDown(VK_SHIFT) && exceptVk != VK_LSHIFT && exceptVk != VK_RSHIFT) m |= KB_MOD_SHIFT;
    if (RawDown(VK_MENU) && exceptVk != VK_LMENU && exceptVk != VK_RMENU) m |= KB_MOD_ALT;
    return m;
}

// exatamente os mods do binding (nada a mais, nada a menos)
static bool ModsOk(int mask) { return HeldMods(0) == mask; }

static bool KeyDown(int vk)
{
    if (vk <= 0 || vk >= 256) return false;
    if (g_keysDown[vk]) return true;
    return RawDown(vk);
}

static bool IsModVk(int vk)
{
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
}

static void RefreshBindConflicts()
{
    g_bindConflict[0] = 0;
    for (int i = 0; i < BIND_COUNT; ++i) g_clash[i] = false;
    for (int i = 0; i < BIND_COUNT; ++i)
    {
        if (!g_bindTable[i].vk || *g_bindTable[i].vk <= 0) continue;
        for (int j = i + 1; j < BIND_COUNT; ++j)
        {
            if (!g_bindTable[j].vk || *g_bindTable[j].vk != *g_bindTable[i].vk) continue;
            if (g_bindMods[i] != g_bindMods[j]) continue;      // SHIFT+MOUSE5 x MOUSE5 e legitimo
            g_clash[i] = g_clash[j] = true;
            if (!g_bindConflict[0])
            {
                char a[48];
                BindFullBuf(i, a, sizeof(a));
                snprintf(g_bindConflict, sizeof(g_bindConflict),
                         "%s e %s usam %s - o segundo perde a corrida",
                         g_bindTable[i].label, g_bindTable[j].label, a);
            }
        }
    }
}

static void ClearBind(int i)
{
    const Bind& b = g_bindTable[i];
    if (!b.vk) return;
    if (!b.clearable) { Toast("%s cannot be left without a key", b.label); return; }
    *b.vk = 0;
    g_bindMods[i] = 0;
    if (b.gate) { g_bindMode[i] = ACT_HOLD; g_latched[i] = false; }
    RefreshBindConflicts();
    MarkBindDirty();
    Toast("%s: no key", b.label);
}

static void PushEvent(int vk)
{
    const int next = (g_evHead + 1) % 64;
    if (next == g_evTail) return;    // fila cheia: descarta, borda nao pode travar nada
    g_events[g_evHead] = vk + 1;
    g_evTick[g_evHead] = GetTickCount();
    g_evHead = next;
}

static int FindBindByVk(int vk)
{
    for (int i = 0; i < BIND_COUNT; ++i)
        if (g_bindTable[i].vk && *g_bindTable[i].vk > 0 && *g_bindTable[i].vk == vk) return i;
    return -1;
}

// so e "nossa" se a combinacao inteira bater; senao a tecla pertence ao jogo
static bool OwnsEdge(int vk)
{
    if (g_pendingBind >= 0) return true;
    for (int i = 0; i < BIND_COUNT; ++i)
        if (g_bindTable[i].vk && *g_bindTable[i].vk == vk && *g_bindTable[i].vk > 0 &&
            HeldMods(vk) == g_bindMods[i]) return true;
    return false;
}

static inline bool IsGateBind(int i) { return i == BIND_AIM || i == BIND_TRIG; }

static void KeyEdge(int vk, bool down)
{
    if (vk <= 0 || vk >= 256) return;
    if (!down) { g_keysDown[vk] = false; return; }
    if (g_keysDown[vk]) return;      // repeat de teclado nao gera nova borda
    g_keysDown[vk] = true;
    PushEvent(vk);
}

static LRESULT CALLBACK KbHook(int code, WPARAM w, LPARAM l)
{
    if (code >= 0)
    {
        const int vk = (int)((const KBDLLHOOKSTRUCT*)l)->vkCode;
        const bool down = (w == WM_KEYDOWN || w == WM_SYSKEYDOWN);
        if (down || (w == WM_KEYUP || w == WM_SYSKEYUP))
        {
            KeyEdge(vk, down);
            ++g_kbHookHits;
            // AIM e TRIG nunca sao engolidos: o jogo precisa ver a tecla para
            // atirar/mirar naturalmente enquanto o cheat acompanha.
            const int bi = FindBindByVk(vk);
            const bool ours = (g_pendingBind >= 0) || (bi >= 0 && !IsGateBind(bi) && OwnsEdge(vk));
            if (down && ours) return 1;
        }
    }
    return CallNextHookEx(g_kbHook, code, w, l);
}

static LRESULT CALLBACK MsHook(int code, WPARAM w, LPARAM l)
{
    if (code >= 0)
    {
        int vk = 0;
        bool down = false;
        switch (w)
        {
        case WM_LBUTTONDOWN: vk = VK_LBUTTON;  down = true; break;
        case WM_LBUTTONUP:   vk = VK_LBUTTON;  break;
        case WM_RBUTTONDOWN: vk = VK_RBUTTON;  down = true; break;
        case WM_RBUTTONUP:   vk = VK_RBUTTON;  break;
        case WM_MBUTTONDOWN: vk = VK_MBUTTON;  down = true; break;
        case WM_MBUTTONUP:   vk = VK_MBUTTON;  break;
        case WM_XBUTTONDOWN: down = true;
        case WM_XBUTTONUP:
            vk = (HIWORD(((const MSLLHOOKSTRUCT*)l)->mouseData) & 1) ? VK_XBUTTON1 : VK_XBUTTON2;
            break;
        default: break;
        }
        if (vk)
        {
            KeyEdge(vk, down);
            const int bi = FindBindByVk(vk);
            const bool ours = (g_pendingBind >= 0) || (bi >= 0 && !IsGateBind(bi) && OwnsEdge(vk));
            if (down && ours) return 1;
        }
    }
    return CallNextHookEx(g_msHook, code, w, l);
}

static void InstallHooks(HINSTANCE hi)
{
    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, KbHook, hi, 0);
    g_msHook = SetWindowsHookExW(WH_MOUSE_LL, MsHook, hi, 0);
    L("keybinds: hook_teclado=%d hook_mouse=%d\n", (int)(g_kbHook != nullptr), (int)(g_msHook != nullptr));
}

static void RemoveHooks()
{
    if (g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = nullptr; }
    if (g_msHook) { UnhookWindowsHookEx(g_msHook); g_msHook = nullptr; }
}

// Fallback que nao depende de hook: varremos o estado GLOBAL das teclas. Importa
// rodar MESMO com o hook instalado — quando o jogo esta elevado, o Windows pula o
// nosso WH_KEYBOARD_LL, mas GetAsyncKeyState continua lendo a tecla fisica.
static void ScanAsyncKey(int vk)
{
    if (vk <= 0 || vk >= 256) return;
    const bool down = RawDown(vk);
    if (down == g_keysDown[vk]) return;
    g_keysDown[vk] = down;
    if (down) { PushEvent(vk); ++g_fallbackHits; }
}

static void PollAsyncFallback()
{
    if (g_pendingBind >= 0)
    {
        for (int vk = 1; vk < 256; ++vk) ScanAsyncKey(vk);
        return;
    }
    for (int i = 0; i < BIND_COUNT; ++i)
        if (g_bindTable[i].vk) ScanAsyncKey(*g_bindTable[i].vk);
    ScanAsyncKey(VK_CONTROL); ScanAsyncKey(VK_SHIFT); ScanAsyncKey(VK_MENU);
}

static void BindDefaults()
{
    g_bindTable[BIND_MENU].vk = &g_cfg.menuKey;
    g_bindTable[BIND_AIM].vk = &g_cfg.aimKey;
    g_bindTable[BIND_TRIG].vk = &g_cfg.trigKey;
    g_bindTable[BIND_ESP].vk = &g_cfg.espKey;
    g_bindTable[BIND_HUD].vk = &g_cfg.hudKey;
    g_bindTable[BIND_EXIT].vk = &g_cfg.exitKey;
    LoadBindsFile();
    for (int i = 0; i < BIND_COUNT; ++i)
    {
        g_bindMode[i] = Cli(g_bindMode[i], 0, ACT_COUNT - 1);
        g_bindMods[i] &= (KB_MOD_CTRL | KB_MOD_SHIFT | KB_MOD_ALT);
        if (!g_bindTable[i].gate && g_bindMode[i] != ACT_TOGGLE) g_bindMode[i] = ACT_HOLD;
        if (g_bindMode[i] != ACT_TOGGLE) g_latched[i] = false;
        if (g_bindTable[i].vk && *g_bindTable[i].vk <= 0 && !g_bindTable[i].clearable)
            *g_bindTable[i].vk = g_bindTable[i].def;
    }
    RefreshBindConflicts();
}

// Uma porta continua (aim/trig) esta ativa agora?
static bool BindActive(int i)
{
    const Bind& b = g_bindTable[i];
    const int mode = Cli(g_bindMode[i], 0, ACT_COUNT - 1);
    if (mode == ACT_ALWAYS) return true;
    if (!b.vk || *b.vk <= 0)
    {
        // sem tecla: o aim nao exige porta (como o gate antigo `key > 0 &&`), o
        // trigger segue o aim, e os toggles ficam simplesmente inacessiveis
        if (i == BIND_AIM) return true;
        if (i == BIND_TRIG) return BindActive(BIND_AIM);
        return false;
    }
    if (mode == ACT_TOGGLE) return g_latched[i];
    return KeyDown(*b.vk) && ModsOk(g_bindMods[i]);
}

static bool AimGate() { return g_cfg.aimEnabled && BindActive(BIND_AIM); }
static bool TrigGate() { return g_cfg.trigEnabled && BindActive(BIND_TRIG); }

// Consome a fila. Retorna o indice do bind a acionar neste frame, ou -1.
static int PollBindAction()
{
    PollAsyncFallback();     // sempre: espelha o estado global e cobre o hook pulado por IL
    int act = -1;
    const DWORD now = GetTickCount();
    if (g_pendingBind >= 0 && now - g_captureT0 > kCaptureMs)
    {
        g_pendingBind = -1;
        Toast("capture timed out");
    }
    for (int guard = 0; g_evTail != g_evHead && guard < 8; ++guard)
    {
        const int vk = g_events[g_evTail] - 1;
        const DWORD tick = g_evTick[g_evTail];
        g_evTail = (g_evTail + 1) % 64;
        if (now - tick > 1000) continue;   // borda antiga (fila parada): ignora
        if (vk == VK_ESCAPE && g_pendingBind >= 0) { g_pendingBind = -1; Toast("capture cancelled"); continue; }
        if (g_pendingBind >= 0)
        {
            const int i = g_pendingBind;
            Bind& b = g_bindTable[i];
            if (IsModVk(vk)) continue;     // so modificador: espera uma tecla real
            *b.vk = vk;
            g_bindMods[i] = HeldMods(vk);
            if (b.gate) g_latched[i] = false;
            g_pendingBind = -1;
            char nm[56];
            BindFullBuf(i, nm, sizeof(nm));
            Toast("%s = %s", b.label, nm);
            RefreshBindConflicts();
            MarkBindDirty();
            continue;
        }
        const int i = FindBindByVk(vk);
        if (i >= 0 && now - g_lastFire[i] >= kDebounceMs && HeldMods(vk) == g_bindMods[i])
        {
            g_lastFire[i] = now;
            if (g_bindTable[i].gate && g_bindMode[i] == ACT_TOGGLE) g_latched[i] = !g_latched[i];
            act = i;      // a ultima borda da fila vence (o normal e haver uma so)
        }
    }
    return act;
}

// ---------------------------------------------------------------------------
// linhas do menu
// ---------------------------------------------------------------------------
struct Lay
{
    ImDrawList* dl = nullptr;
    float x = 0.f, r = 0.f, y = 0.f;   // x/r = margens do conteudo, y = cursor
    float vy0 = 0.f, vy1 = 0.f;        // banda visivel (rolagem)
    bool changed = false;
};

struct TItem { const char* id; const char* label; bool* v; };

static const char* kModeName[ACT_COUNT] = { "HOLD", "TOGGLE", "ALWAYS" };
static const float kRowH = 34.f;

static bool InView(const Lay& L, float rowY, float rh)
{
    return rowY + rh > L.vy0 && rowY < L.vy1;
}

static bool InView(const Lay& L, float rowY) { return InView(L, rowY, UPX(kRowH)); }

static void Hairline(const Lay& L, float y)
{
    L.dl->AddLine(ImVec2(L.x + UPX(14.f), y), ImVec2(L.r - UPX(14.f), y), WithA(T.edge, .26f), 1.f);
}

// contador de secao: on/tot para o rotulo "3/8"
static void CountOn(std::initializer_list<bool> v, int& on, int& tot)
{
    on = 0;
    tot = (int)v.size();
    for (bool b : v) if (b) ++on;
}

static ImGuiID Fnv(const char* s)
{
    ImGuiID h = 2166136261u;
    for (; *s; ++s) { h ^= (unsigned char)*s; h *= 16777619u; }
    return h;
}

struct SecSlot { ImGuiID id = 0; bool open = true; };
static SecSlot g_secs[48];

static bool SecIsOpen(ImGuiID id)
{
    for (int i = 0; i < 48; ++i) if (g_secs[i].id == id) return g_secs[i].open;
    return true;
}

static void SecSetOpen(ImGuiID id, bool v)
{
    for (int i = 0; i < 48; ++i) if (g_secs[i].id == id) { g_secs[i].open = v; return; }
    for (int i = 0; i < 48; ++i) if (g_secs[i].id == 0) { g_secs[i].id = id; g_secs[i].open = v; return; }
}

// --- cartao da secao. O fundo precisa ser submetido ANTES das linhas de dentro,
// mas a altura so fica conhecida depois: por isso o DrawMenu abre dois canais no
// draw list (0 = fundos, 1 = conteudo) e CardClose pinta no canal 0.
static float g_cy0 = 0.f, g_cx0 = 0.f, g_cx1 = 0.f;
static bool g_cardOn = false;
static int g_secGlyph = 0;   // glifo padrao dos cartoes da aba ativa

static void CardClose(ImDrawList* dl, float y1)
{
    if (!g_cardOn) return;
    g_cardOn = false;
    if (y1 - g_cy0 < UPX(12.f)) return;
    dl->ChannelsSetCurrent(0);
    Cham(dl, ImVec2(g_cx0, g_cy0), ImVec2(g_cx1, y1), UPX(T.rad), CH_ALL, WithA(T.panel, .94f),
         WithA(T.edge, .95f));
    dl->ChannelsSetCurrent(1);
}

static void CardOpen(const Lay& L, float y0)
{
    g_cardOn = true;
    g_cy0 = y0;
    g_cx0 = L.x;
    g_cx1 = L.r;
}

// cabecalho do cartao: glifo vermelho + titulo caixa-alta + contador + chevron
static bool SectionH(Lay& L, const char* key, const char* label, int on, int tot, int glyph = -1)
{
    if (g_cardOn)
    {
        CardClose(L.dl, L.y + UPX(6.f));
        L.y += UPX(18.f);
    }
    const float rowY = L.y, rh = UPX(40.f);
    const ImGuiID id = Fnv(key);
    const bool open = SecIsOpen(id);
    const bool vis = InView(L, rowY, rh);
    const bool click = Hit(key, ImVec2(L.x + UPX(6.f), rowY), ImVec2(L.r - UPX(6.f), rowY + rh)) && vis;
    const float hov = AnimTo(id, (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    if (click) SecSetOpen(id, !open);
    CardOpen(L, rowY);
    if (glyph < 0) glyph = g_secGlyph;
    if (vis)
    {
        ImDrawList* dl = L.dl;
        TabGlyph(dl, glyph, ImVec2(L.x + UPX(25.f), rowY + UPX(21.f)), UPX(16.f),
                 open ? T.red : LerpC(T.faint, T.dim, hov));
        char lab[96];
        snprintf(lab, sizeof(lab), open ? "%s" : "%s  ·  closed", label);
        TxtSp(dl, T.bold, UPX(12.f), ImVec2(L.x + UPX(42.f), rowY + UPX(14.f)),
              open ? T.ink : T.faint, lab, UPX(1.5f));
        if (tot > 0)
        {
            char c[16];
            snprintf(c, sizeof(c), "%d/%d", on, tot);
            const float w = TW(T.mono, UPX(10.5f), c);
            Txt(dl, T.mono, UPX(10.5f), ImVec2(L.r - UPX(34.f) - w, rowY + UPX(15.f)),
                on ? T.accent : T.faint, c);
        }
        // chevron: o unico indicador de colapso que nao precisa de legenda
        const float cx = L.r - UPX(20.f), cy = rowY + UPX(20.f);
        const ImU32 cc = LerpC(T.faint, T.ink, .3f + .7f * hov);
        if (open)
        {
            dl->AddLine(ImVec2(cx - UPX(4.f), cy - UPX(1.5f)), ImVec2(cx, cy + UPX(2.5f)), cc, UPX(1.5f));
            dl->AddLine(ImVec2(cx, cy + UPX(2.5f)), ImVec2(cx + UPX(4.f), cy - UPX(1.5f)), cc, UPX(1.5f));
        }
        else
        {
            dl->AddLine(ImVec2(cx - UPX(2.f), cy - UPX(4.f)), ImVec2(cx + UPX(3.f), cy), cc, UPX(1.5f));
            dl->AddLine(ImVec2(cx + UPX(3.f), cy), ImVec2(cx - UPX(2.f), cy + UPX(4.f)), cc, UPX(1.5f));
        }
        dl->AddLine(ImVec2(L.x + UPX(14.f), rowY + rh - UPX(1.f)),
                    ImVec2(L.r - UPX(14.f), rowY + rh - UPX(1.f)), WithA(T.edge, .8f), 1.f);
    }
    L.y += rh;
    return open;
}

static void ToggleRow(Lay& L, const char* id, const char* label, bool* v)
{
    const float rowY = L.y;
    const float rh = UPX(kRowH);
    ImGui::PushID(id);
    const bool vis = InView(L, rowY, rh);
    const ImVec2 tg(L.r - UPX(54.f), rowY + UPX((kRowH - 20.f) * .5f));
    const bool rowClick = Hit("##row", ImVec2(L.x, rowY), ImVec2(L.r, rowY + rh)) && vis;
    const float rhov = AnimTo(ImGui::GetID("##row"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    const bool swClick = Hit("##sw", tg, ImVec2(tg.x + UPX(38.f), tg.y + UPX(20.f))) && vis;
    const float shov = AnimTo(ImGui::GetID("##sw"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    ImGui::PopID();
    if (rowClick || swClick) { *v = !*v; MarkDirty(); L.changed = true; }
    if (!vis) { L.y += rh; return; }
    if (rhov > .01f)
        Cham(L.dl, ImVec2(L.x + UPX(6.f), rowY + UPX(1.f)), ImVec2(L.r - UPX(6.f), rowY + rh - UPX(1.f)),
             UPX(6.f), CH_ALL, WithA(T.panelHi, .55f * rhov));
    Txt(L.dl, T.text, UPX(13.f), ImVec2(L.x + UPX(14.f), rowY + UPX(10.f)),
        *v ? T.ink : LerpC(T.dim, T.faint, .4f), label);
    ToggleSw(L.dl, tg, *v, shov);
    L.y += rh;
}

// grade compacta: a mesma informacao com metade da altura
static void ToggleGrid(Lay& L, const TItem* items, int n, int cols)
{
    const float gap = UPX(6.f);
    const float cw = ((L.r - L.x) - gap * (float)(cols - 1)) / (float)cols;
    const float rh = UPX(25.f);
    for (int i = 0; i < n; ++i)
    {
        const int c = i % cols, rr = i / cols;
        const ImVec2 a(L.x + (cw + gap) * (float)c, L.y + rh * (float)rr);
        const ImVec2 b(a.x + cw, a.y + rh);
        const bool vis = InView(L, a.y, rh);
        ImGui::PushID(items[i].id);
        const bool click = Hit("##g", a, b) && vis;
        const float hov = AnimTo(ImGui::GetID("##g"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
        ImGui::PopID();
        const bool on = *items[i].v;
        if (click) { *items[i].v = !on; MarkDirty(); L.changed = true; }
        if (!vis) continue;
        if (hov > .01f)
            Cham(L.dl, a, b, UPX(5.f), CH_ALL, WithA(T.panelHi, .55f * hov));
        if (on)
            L.dl->AddRectFilled(ImVec2(a.x, a.y + UPX(5.f)), ImVec2(a.x + UPX(2.5f), b.y - UPX(5.f)), T.accent, 1.f);
        const ImVec2 qa(a.x + UPX(11.f), a.y + UPX(7.f)), qb(qa.x + UPX(11.f), qa.y + UPX(11.f));
        Cham(L.dl, qa, qb, UPX(3.f), CH_ALL, on ? T.accent : T.panelLo,
             on ? WithA(T.accent, .9f) : WithA(T.edgeHi, .8f));
        if (on)
        {
            L.dl->AddLine(ImVec2(qa.x + UPX(2.4f), qa.y + UPX(5.6f)), ImVec2(qa.x + UPX(4.8f), qb.y - UPX(2.4f)),
                          IM_COL32(255, 255, 255, 235), UPX(1.5f));
            L.dl->AddLine(ImVec2(qa.x + UPX(4.8f), qb.y - UPX(2.4f)), ImVec2(qb.x - UPX(1.6f), qa.y + UPX(2.2f)),
                          IM_COL32(255, 255, 255, 235), UPX(1.5f));
        }
        Txt(L.dl, T.text, UPX(12.f), ImVec2(qb.x + UPX(8.f), a.y + UPX(6.f)),
            on ? T.ink : LerpC(T.dim, T.faint, .45f), items[i].label);
    }
    L.y += rh * (float)((n + cols - 1) / cols) + UPX(4.f);
}

static void SliderRow(Lay& L, const char* id, const char* label, float* v, float lo, float hi, const char* fmt)
{
    const float rowY = L.y;
    const float rh = UPX(kRowH);
    const bool vis = InView(L, rowY, rh);
    if (vis) Txt(L.dl, T.text, UPX(12.5f), ImVec2(L.x + UPX(14.f), rowY + UPX(11.f)), T.dim, label);
    const float labW = MinF(UPX(150.f), (L.r - L.x) * .32f);
    const float txtR = L.r - UPX(20.f);
    // a trilha para onde o cursor no maximo nao encosta no texto do valor
    char probe[32];
    snprintf(probe, sizeof(probe), fmt, hi);
    const float pad = MaxF(UPX(48.f), TW(T.mono, UPX(11.f), probe) + UPX(26.f));
    const ImVec2 a(L.x + labW + UPX(16.f), rowY + UPX(14.f)), b(L.r - pad, rowY + UPX(21.f));
    bool ch = false;
    if (vis) SliderDrag(L.dl, id, a, b, v, lo, hi, fmt, &ch, txtR);
    else Hit(id, a, b);
    if (ch) { MarkDirty(); L.changed = true; }
    if (vis) Hairline(L, rowY + rh - .5f);
    L.y += rh;
}

static void SliderRowInt(Lay& L, const char* id, const char* label, int* v, int lo, int hi)
{
    float f = (float)*v;
    const float before = f;
    SliderRow(L, id, label, &f, (float)lo, (float)hi, "%.0f");
    if (f != before) *v = (int)(f + .5f);
}

static void SegRow(Lay& L, const char* id, const char* label, int* v, const char* const* opts, int n, ImU32 col)
{
    const float rowY = L.y;
    const float rh = UPX(kRowH);
    const bool vis = InView(L, rowY, rh);
    if (vis) Txt(L.dl, T.text, UPX(12.5f), ImVec2(L.x + UPX(14.f), rowY + UPX(10.f)), T.dim, label);
    const float w = MinF(UPX(250.f), (L.r - L.x) - UPX(170.f));
    const ImVec2 a(L.r - UPX(16.f) - w, rowY + UPX(6.f)), b(a.x + w, rowY + UPX(27.f));
    const int before = *v;
    if (vis) *v = Segmented(L.dl, id, a, b, opts, n, *v, col);
    else Hit(id, a, b);
    if (*v != before) { MarkDirty(); L.changed = true; }
    L.y += rh;
}

// linha de atalho: rotulo + hint + keycap + chip de mods + modo (so para portas)
static void BindRow(Lay& L, int idx)
{
    const Bind& b = g_bindTable[idx];
    const float rowY = L.y;
    const float rh = b.gate ? UPX(56.f) : UPX(kRowH);
    const bool waiting = g_pendingBind == idx;
    char key[32];
    BindKeyBuf(idx, key, sizeof(key));
    const char* txt = waiting ? "PRESS KEY" : key;

    ImGui::PushID(b.id);
    const bool vis = InView(L, rowY, rh);
    const bool rowClick = Hit("##row", ImVec2(L.x, rowY), ImVec2(L.r, rowY + rh)) && vis;
    const float rhov = AnimTo(ImGui::GetID("##row"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    ImVec2 ksz = KeyCapSize(txt);
    if (ksz.x < UPX(64.f)) ksz.x = UPX(64.f);
    const ImVec2 kb(L.r - UPX(52.f), rowY + rh - UPX(6.f));
    const ImVec2 ka(kb.x - ksz.x, kb.y - ksz.y);
    const bool capClick = Hit("##cap", ka, kb) && vis;
    const ImVec2 ca(kb.x + UPX(6.f), rowY + UPX(5.f)), cb(ca.x + UPX(19.f), ca.y + UPX(19.f));
    const bool clearClick = b.clearable && Hit("##clr", ca, cb) && vis;
    const float chov = b.clearable ? AnimTo(ImGui::GetID("##clr"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f) : 0.f;
    const bool modsClick = !waiting && Hit("##mods", ImVec2(ka.x - UPX(96.f), ka.y), ImVec2(ka.x - UPX(6.f), kb.y)) && vis;
    const float mhov = AnimTo(ImGui::GetID("##mods"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    int modeUi = g_bindMode[idx];
    if (b.gate)
    {
        const ImVec2 sa(L.x + UPX(14.f), rowY + rh - UPX(23.f)), sb(sa.x + UPX(200.f), sa.y + UPX(20.f));
        modeUi = Segmented(L.dl, "##mode", sa, sb, kModeName, ACT_COUNT, modeUi, T.cyan);
    }
    ImGui::PopID();

    if (waiting) { if (capClick || rowClick) { g_pendingBind = -1; Toast("capture cancelled"); } }
    else if (capClick || rowClick) { g_pendingBind = idx; g_captureT0 = GetTickCount(); }
    if (clearClick) ClearBind(idx);
    if (modsClick)
    {
        const int next = (g_bindMods[idx] + 1) & 7;
        g_bindMods[idx] = (next == 7) ? 0 : next;   // 7 = os tres ao mesmo tempo: nao util
        RefreshBindConflicts();
        MarkBindDirty();
        char nm[56];
        BindFullBuf(idx, nm, sizeof(nm));
        Toast("%s = %s", b.label, nm);
    }
    if (b.gate && modeUi != g_bindMode[idx])
    {
        g_bindMode[idx] = modeUi;
        g_latched[idx] = false;
        if (modeUi == ACT_ALWAYS && b.vk && *b.vk <= 0) *b.vk = b.def;
        MarkBindDirty();
    }

    if (!vis) { L.y += rh; return; }
    const bool live = b.gate ? BindActive(idx) : (b.vk && *b.vk > 0 && KeyDown(*b.vk) && ModsOk(g_bindMods[idx]));
    if (rhov > .01f)
        Cham(L.dl, ImVec2(L.x + UPX(3.f), rowY + UPX(1.f)), ImVec2(L.r - UPX(3.f), rowY + rh - UPX(1.f)),
             UPX(6.f), CH_DIAG2, WithA(T.panelHi, .6f * rhov));
    Txt(L.dl, waiting ? T.bold : T.text, UPX(13.f), ImVec2(L.x + UPX(14.f), rowY + (b.gate ? UPX(4.f) : UPX(6.f))),
        waiting ? T.accent : T.ink, b.label);
    // na captura, a segunda linha da linha vira a instrucao: nao ha espaco livre
    // ao lado da keycap e texto em cima da keycap e ilegivel
    const int hm = waiting ? HeldMods(0) : 0;
    const char* line2 = b.hint;
    ImU32 line2c = T.faint;
    if (waiting)
    {
        line2 = hm ? "mods: hold and release the key (ESC cancels)" : "release a key (ESC cancels)";
        line2c = hm ? T.gold : T.accent;
    }
    Txt(L.dl, T.text, UPX(10.5f), ImVec2(L.x + UPX(14.f), rowY + UPX(21.f)), line2c, line2);
    if (b.gate)
    {
        const char* st = g_bindMode[idx] == ACT_ALWAYS ? "always on"
                       : (g_bindMode[idx] == ACT_TOGGLE ? (g_latched[idx] ? "latched ON" : "latched OFF")
                       : (live ? "held right now" : "key free"));
        Txt(L.dl, T.mono, UPX(10.5f), ImVec2(L.x + UPX(226.f), rowY + rh - UPX(21.f)),
            live ? T.good : T.faint, st);
    }
    // chip de modificadores: clicavel (CTRL -> SHIFT -> ALT -> ...)
    {
        const char* m = kModName[g_bindMods[idx] & 7];
        const float mw = TW(T.mono, UPX(9.5f), m[0] ? m : "NO MOD") + UPX(12.f);
        const ImVec2 ma(ka.x - mw - UPX(8.f), ka.y + UPX(2.f)), mb(ma.x + mw, kb.y - UPX(2.f));
        const ImU32 mc = m[0] ? T.gold : T.edge;
        Cham(L.dl, ma, mb, UPX(4.f), CH_DIAG2, WithA(m[0] ? T.gold : T.panelHi, .12f + .2f * mhov),
             WithA(mc, .55f + .4f * mhov));
        TxtC(L.dl, T.mono, UPX(9.5f), ImVec2((ma.x + mb.x) * .5f, (ma.y + mb.y) * .5f - UPX(.5f)),
             m[0] ? LerpC(T.gold, T.ink, .4f) : T.faint, m[0] ? m : "NO MOD");
    }
    KeyCap(L.dl, kb, ksz, waiting ? "PRESS KEY" : key, waiting || live, waiting);
    if (b.clearable)
    {
        Cham(L.dl, ca, cb, UPX(5.f), CH_DIAG, WithA(T.panelHi, .9f * chov),
             WithA(chov > .02f ? T.bad : T.edge, .5f + .5f * chov));
        TxtC(L.dl, T.bold, UPX(10.5f), ImVec2((ca.x + cb.x) * .5f, (ca.y + cb.y) * .5f - UPX(.5f)),
             LerpC(T.faint, T.bad, chov), "x");
    }
    Hairline(L, rowY + rh - .5f);
    L.y += rh;
}

// swatch + editor inline (um aberto por vez, identificado por slot)
static void ColorRow(Lay& L, const char* id, int slot, const char* label, ImVec4* c)
{
    static int s_open = -1;
    const float rowY = L.y;
    const bool vis = InView(L, rowY, UPX(26.f));
    if (vis) Txt(L.dl, T.text, UPX(12.5f), ImVec2(L.x + UPX(14.f), rowY + UPX(6.f)), T.dim, label);
    ImGui::PushID(id);
    const ImVec2 a(L.r - UPX(88.f), rowY + UPX(2.f)), b(a.x + UPX(74.f), a.y + UPX(20.f));
    const bool click = Hit("##col", a, b) && vis;
    const float hov = AnimTo(ImGui::GetID("##col"), (ImGui::IsItemHovered() && vis) ? 1.f : 0.f);
    ImGui::PopID();
    if (click) s_open = (s_open == slot) ? -1 : slot;
    if (vis)
    {
        Cham(L.dl, a, b, UPX(5.f), CH_DIAG, Col(*c), WithA(T.ink, .3f + .45f * hov));
        char hex[16];
        snprintf(hex, sizeof(hex), "#%02X%02X%02X", (int)(c->x * 255.f), (int)(c->y * 255.f), (int)(c->z * 255.f));
        Txt(L.dl, T.mono, UPX(10.5f), ImVec2(L.x + UPX(14.f), rowY + UPX(19.f)), T.faint, hex);
    }
    L.y += UPX(26.f);
    if (s_open == slot)
    {
        ImGui::SetCursorScreenPos(ImVec2(L.x + UPX(14.f), L.y));
        ImGui::PushItemWidth(UPX(200.f));
        const ImVec4 before = *c;
        ImGui::ColorEdit4("##pick", &c->x, ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoLabel |
                                             ImGuiColorEditFlags_NoInputs);
        ImGui::PopItemWidth();
        if (before.x != c->x || before.y != c->y || before.z != c->z) MarkDirty();
        L.y += UPX(24.f);
    }
    if (vis) Hairline(L, L.y - UPX(2.f));
}

static void InfoCard(Lay& L, const char* k, const char* v, ImU32 col)
{
    const float rowY = L.y;
    const float rh = UPX(29.f);
    if (InView(L, rowY, rh))
    {
        Cham(L.dl, ImVec2(L.x + UPX(12.f), rowY), ImVec2(L.r - UPX(12.f), rowY + rh), UPX(6.f), CH_ALL,
             WithA(T.panelLo, .85f), WithA(T.edge, .7f));
        TxtSp(L.dl, T.bold, UPX(10.f), ImVec2(L.x + UPX(20.f), rowY + UPX(10.f)), T.faint, k, UPX(.9f));
        Txt(L.dl, T.mono, UPX(11.5f), ImVec2(L.r - UPX(20.f) - TW(T.mono, UPX(11.5f), v), rowY + UPX(8.f)), col, v);
    }
    L.y += rh + UPX(2.f);
}

static void Note(Lay& L, const char* s)
{
    if (InView(L, L.y, UPX(16.f))) Txt(L.dl, T.text, UPX(10.5f), ImVec2(L.x + UPX(14.f), L.y), T.faint, s);
    L.y += UPX(16.f);
}

// ---------------------------------------------------------------------------
// abas
// ---------------------------------------------------------------------------
static void TabEsp(Lay& L)
{
    int on, tot;

    SectionH(L, "esp_box", "BOX STYLE", 0, 0, 2);
    {
        static const char* kBox[3] = { "NONE", "CORNERS", "FULL" };
        int mode = g_cfg.boxFull ? 2 : (g_cfg.boxCorner ? 1 : 0);
        const int before = mode;
        SegRow(L, "boxmode", "Style", &mode, kBox, 3, T.red);
        if (mode != before)
        {
            g_cfg.boxCorner = mode != 0;
            g_cfg.boxFull = mode == 2;
            MarkDirty();
        }
        static int s_lastBox = -1;
        if (s_lastBox != mode)
        {
            s_lastBox = mode;
            ::L("box: estilo '%s' -> corner=%d full=%d espEnabled=%d (menu)\n",
                kBox[mode], (int)g_cfg.boxCorner, (int)g_cfg.boxFull, (int)g_cfg.espEnabled);
        }
    }
    ToggleRow(L, "glow", "Line glow", &g_cfg.glow);

    CountOn({ g_cfg.skeleton, g_cfg.headDot, g_cfg.name, g_cfg.heroTag, g_cfg.dist, g_cfg.healthBar,
              g_cfg.healthText, g_cfg.snap, g_cfg.offscreen, g_cfg.fovCircle }, on, tot);
    if (SectionH(L, "esp_elem", "TARGET ELEMENTS", on, tot, 0))
    {
        static const TItem kItems[] = {
            { "skel", "Skeleton", &g_cfg.skeleton },
            { "head", "Head dot", &g_cfg.headDot },
            { "name", "Name", &g_cfg.name },
            { "hero", "Hero in name", &g_cfg.heroTag },
            { "dist", "Distance", &g_cfg.dist },
            { "hp", "Health bar", &g_cfg.healthBar },
            { "htext", "Health number", &g_cfg.healthText },
            { "snap", "Snapline", &g_cfg.snap },
            { "off", "Offscreen arrows", &g_cfg.offscreen },
            { "fov", "FOV circle", &g_cfg.fovCircle },
        };
        ToggleGrid(L, kItems, (int)(sizeof(kItems) / sizeof(kItems[0])), 2);
        if (g_cfg.skeleton) SliderRowInt(L, "bonemax", "Bones read per target", &g_cfg.boneMax, 1, 16);
        if (g_cfg.snap)
        {
            static const char* kFrom[3] = { "LEFT", "BOTTOM", "CENTER" };
            static const char* kTo[3] = { "TOP", "BOTTOM", "CENTER" };
            SegRow(L, "snapfrom", "Line origin", &g_cfg.snapFrom, kFrom, 3, T.cyan);
            SegRow(L, "snappro", "Line anchor", &g_cfg.snapTo, kTo, 3, T.cyan);
        }
    }

    CountOn({ g_cfg.showTeammate, g_cfg.showSelf, g_cfg.hideDead, g_cfg.onlyEnemiesEsp, g_cfg.onlyVisible }, on, tot);
    if (SectionH(L, "esp_who", "WHO SHOWS", on, tot, 1))
    {
        static const TItem kItems[] = {
            { "mate", "Teammates", &g_cfg.showTeammate },
            { "self", "My player", &g_cfg.showSelf },
            { "dead", "Hide the dead", &g_cfg.hideDead },
            { "onlyen", "Enemies only", &g_cfg.onlyEnemiesEsp },
            { "visonly", "Visible only", &g_cfg.onlyVisible },
        };
        ToggleGrid(L, kItems, (int)(sizeof(kItems) / sizeof(kItems[0])), 2);
        Note(L, "\"Visible only\" runs the geometry check: one extra read per target.");
    }

    SectionH(L, "esp_measure", "MEASURES", 0, 0, 6);
    SliderRow(L, "thick", "Thickness", &g_cfg.thickness, 1.f, 4.f, "%.1f");
    SliderRow(L, "height", "Hero height", &g_cfg.height, 120.f, 240.f, "%.0f");
    SliderRow(L, "maxdist", "Max distance", &g_cfg.maxDist, 5000.f, 300000.f, "%.0f uu");
    SliderRow(L, "hudsc", "Text scale", &g_cfg.hudScale, .8f, 2.f, "%.2f");
    SliderRow(L, "fovpx", "FOV radius", &g_cfg.fovPx, 40.f, 400.f, "%.0f px");
}

static void TabLook(Lay& L)
{
    int on, tot;

    SectionH(L, "look_pal", "PALETTE", 0, 0, 1);
    {
        struct Pal { const char* name; ImVec4 en, ma, se, de; };
        static const Pal kPals[] = {
            { "CLASSIC",   ImVec4(.91f,.19f,.29f,1.f), ImVec4(.18f,.83f,.95f,1.f),
                           ImVec4(.62f,.86f,1.f,1.f),  ImVec4(.35f,.36f,.42f,1.f) },
            { "VANGUARD",  ImVec4(.10f,.78f,.90f,1.f), ImVec4(.35f,.92f,.66f,1.f),
                           ImVec4(.78f,.96f,1.f,1.f),  ImVec4(.30f,.33f,.40f,1.f) },
            { "SOLAR",     ImVec4(.97f,.78f,.20f,1.f), ImVec4(1.f,.55f,.20f,1.f),
                           ImVec4(1.f,.92f,.70f,1.f),  ImVec4(.40f,.34f,.26f,1.f) },
            { "NEON",      ImVec4(.98f,.18f,.62f,1.f), ImVec4(.30f,.95f,.72f,1.f),
                           ImVec4(.60f,.70f,1.f,1.f),  ImVec4(.32f,.30f,.40f,1.f) },
        };
        const int np = (int)(sizeof(kPals) / sizeof(kPals[0]));
        const float gap = UPX(10.f);
        const float bw = ((L.r - L.x) - UPX(28.f) - gap * (float)(np - 1)) / (float)np;
        const float rowY = L.y;
        if (InView(L, rowY, UPX(44.f)))
        {
            for (int i = 0; i < np; ++i)
            {
                const ImVec2 a(L.x + UPX(14.f) + (bw + gap) * (float)i, rowY);
                const ImVec2 b(a.x + bw, a.y + UPX(40.f));
                ImGui::PushID(i);
                const bool click = Hit("##pal", a, b);
                const float hov = AnimTo(ImGui::GetID("##pal"), ImGui::IsItemHovered() ? 1.f : 0.f);
                ImGui::PopID();
                const bool mine = fabsf(g_colEnemy.x - kPals[i].en.x) < .01f &&
                                  fabsf(g_colEnemy.z - kPals[i].en.z) < .01f;
                Cham(L.dl, a, b, UPX(7.f), CH_ALL, WithA(T.panelHi, .8f + .2f * hov),
                     WithA(mine ? T.accent : T.edge, .8f + .2f * hov), mine ? 1.6f : 1.f);
                for (int k = 0; k < 4; ++k)
                {
                    const ImVec4& c = k == 0 ? kPals[i].en : k == 1 ? kPals[i].ma : k == 2 ? kPals[i].se : kPals[i].de;
                    const float u = (bw - UPX(14.f)) / 4.f;
                    Cham(L.dl, ImVec2(a.x + UPX(7.f) + u * (float)k, a.y + UPX(7.f)),
                         ImVec2(a.x + UPX(7.f) + u * (float)(k + 1) - UPX(2.f), a.y + UPX(19.f)),
                         UPX(3.f), CH_ALL, Col(c));
                }
                TxtSp(L.dl, T.bold, UPX(9.5f), ImVec2(a.x + UPX(7.f), a.y + UPX(25.f)),
                      mine ? T.accent : LerpC(T.faint, T.ink, hov), kPals[i].name, UPX(.9f));
                if (click)
                {
                    g_colEnemy = kPals[i].en; g_colMate = kPals[i].ma;
                    g_colSelf = kPals[i].se;  g_colDead = kPals[i].de;
                    MarkDirty();
                    Toast("palette %s applied", kPals[i].name);
                }
            }
        }
        L.y += UPX(46.f);
    }
    ColorRow(L, "cEn", 0, "Enemy", &g_colEnemy);
    ColorRow(L, "cMa", 1, "Teammate", &g_colMate);
    ColorRow(L, "cSe", 2, "You", &g_colSelf);
    ColorRow(L, "cDe", 3, "Dead", &g_colDead);
    SliderRow(L, "bright", "ESP brightness", &g_cfg.brightness, 0.3f, 2.f, "%.2fx");

    CountOn({ g_cfg.chams, g_cfg.playerScale }, on, tot);
    if (SectionH(L, "look_body", "CHAMS / SCALE", on, tot, 2))
    {
        ToggleRow(L, "chams", "Chams (fills the body)", &g_cfg.chams);
        if (g_cfg.chams) SliderRow(L, "chamsalpha", "Chams alpha", &g_cfg.chamsAlpha, 20.f, 255.f, "%.0f");
        ToggleRow(L, "pscale", "Enemy scale", &g_cfg.playerScale);
        if (g_cfg.playerScale) SliderRow(L, "pscaleval", "Scale value", &g_cfg.playerScaleVal, 0.25f, 4.f, "%.2fx");
    }

    CountOn({ g_cfg.skyMod }, on, tot);
    if (SectionH(L, "look_sky", "SKYHOOK / WORLD", on, tot, 1))
    {
        ToggleRow(L, "skymod", "Sky color (SkyHook internal)", &g_cfg.skyMod);
        if (g_cfg.skyMod)
        {
            ColorRow(L, "cSky", 4, "Sky color", &g_colSky);
            SliderRow(L, "skyint", "Sky intensity", &g_cfg.skyIntensity, 0.1f, 4.0f, "%.2fx");
        }
    }

    CountOn({ g_cfg.espEnabled, g_cfg.showHud }, on, tot);
    if (SectionH(L, "look_on", "SWITCHES", on, tot, 0))
    {
        ToggleRow(L, "espon", "ESP enabled", &g_cfg.espEnabled);
        ToggleRow(L, "hud", "Compact HUD", &g_cfg.showHud);
    }
}

// Os campos de AMarvelPlayerState: cada linha ligada vira uma leitura extra no
// driver por alvo — por isso ficam agrupadas e colapsaveis.
static void TabData(Lay& L)
{
    int on, tot;
    CountOn({ g_cfg.statsKD, g_cfg.statsAssist, g_cfg.statsStreak, g_cfg.statsScore, g_cfg.statsRank,
              g_cfg.statsDamage, g_cfg.statsHeal, g_cfg.statsHeroDamage, g_cfg.statsHitRate,
              g_cfg.statsLastBlow }, on, tot);
    if (SectionH(L, "data_combat", "COMBAT", on, tot, 3))
    {
        static const TItem kItems[] = {
            { "stkd", "K/D", &g_cfg.statsKD },
            { "sta", "Assists", &g_cfg.statsAssist },
            { "sts", "Streak", &g_cfg.statsStreak },
            { "stsc", "Score", &g_cfg.statsScore },
            { "stkr", "Rank", &g_cfg.statsRank },
            { "std", "Damage", &g_cfg.statsDamage },
            { "sth", "Healing", &g_cfg.statsHeal },
            { "stdh", "Hero damage", &g_cfg.statsHeroDamage },
            { "sthr", "Hit %", &g_cfg.statsHitRate },
            { "stlb", "Last target", &g_cfg.statsLastBlow },
        };
        ToggleGrid(L, kItems, (int)(sizeof(kItems) / sizeof(kItems[0])), 2);
    }

    CountOn({ g_cfg.statsSkin, g_cfg.statsShowHero, g_cfg.statsHeroUid, g_cfg.statsLiving,
              g_cfg.statsOnline, g_cfg.statsPick, g_cfg.statsRespawn, g_cfg.statsBot, g_cfg.statsTrain }, on, tot);
    if (SectionH(L, "data_hero", "HERO / STATE", on, tot, 2))
    {
        static const TItem kItems[] = {
            { "stsk", "Skin (SculptID)", &g_cfg.statsSkin },
            { "stsh", "Displayed hero", &g_cfg.statsShowHero },
            { "sthu", "Hero UID", &g_cfg.statsHeroUid },
            { "stlv", "LivingState", &g_cfg.statsLiving },
            { "ston", "OnlineStatus", &g_cfg.statsOnline },
            { "stpk", "Pick phase", &g_cfg.statsPick },
            { "strs", "Respawn timer", &g_cfg.statsRespawn },
            { "stbt", "Bot (AIDiff)", &g_cfg.statsBot },
            { "sttr", "Training (IsTrainAI)", &g_cfg.statsTrain },
        };
        ToggleGrid(L, kItems, (int)(sizeof(kItems) / sizeof(kItems[0])), 2);
    }

    CountOn({ g_cfg.statsBattle, g_cfg.statsSpectated, g_cfg.statsPtrs }, on, tot);
    if (SectionH(L, "data_extra", "SESSION (extra reads)", on, tot, 6))
    {
        static const TItem kItems[] = {
            { "stbu", "Battle ID", &g_cfg.statsBattle },
            { "stsp", "Spectator", &g_cfg.statsSpectated },
            { "stgp", "GS/GM pointers", &g_cfg.statsPtrs },
        };
        ToggleGrid(L, kItems, (int)(sizeof(kItems) / sizeof(kItems[0])), 2);
    }
    Note(L, "Every enabled field = one extra driver read per target per cycle.");
    Note(L, "Nothing here is decorative: a field only shows in the ESP when enabled.");
}

static void TabAim(Lay& L)
{
    int on, tot;
    CountOn({ g_cfg.aimEnabled, g_cfg.aimEnemiesOnly, g_cfg.aimVisCheck, g_cfg.aimPredict, g_cfg.fovCircle }, on, tot);
    if (SectionH(L, "aim_core", "AIMBOT", on, tot, 3))
    {
        ToggleRow(L, "aimon", "Enable aimbot", &g_cfg.aimEnabled);
        ToggleRow(L, "aimen", "Enemies only", &g_cfg.aimEnemiesOnly);
        ToggleRow(L, "aimvis", "Visibility check", &g_cfg.aimVisCheck);
        ToggleRow(L, "aimpred", "Prediction (velocity lead)", &g_cfg.aimPredict);
        if (g_cfg.aimPredict) SliderRow(L, "aimpredm", "Lead strength", &g_cfg.aimPredMul, 0.f, 2.f, "%.2fx");
    }

    SectionH(L, "aim_bone", "TARGET BONE", 0, 0, 3);
    {
        // Bone selection: 0=HEAD (recomendado), 1=PEITO, 2=QUADRIL, 3=AUTO (seleciona o osso mais proximo por Z)
        // Modo HEAD: mira sempre na cabeca do boneco (melhor para headshots)
        // Modo CHEST: mira no peito (util para combat body shots)
        // Modo PELVIS: mira no quadril (util para tracking de movimento)
        // Modo AUTO: seleciona automaticamente o osso mais proximo pelo Z-position
        static const char* kBone[4] = { "HEAD (cabeca)", "CHEST (peito)", "PELVIS (quadril)", "AUTO (Z-nearest)" };
        // Tooltips por item: 0=mira na cabeca, 1=mira no peito, 2=mira no quadril, 3=selecao automatica
        SegRow(L, "aimbone", "Bone##aimbone_desc", &g_cfg.aimBone, kBone, 4, T.red);
    }

    SectionH(L, "aim_ctrl", "GATE + CONTROL", 0, 0, 5);
    BindRow(L, BIND_AIM);
    SliderRow(L, "aimsmooth", "Smoothness", &g_cfg.aimSmooth, 1.f, 20.f, "%.1f");
    SliderRow(L, "aimfov", "Aim FOV (px)", &g_cfg.aimFov, 40.f, 400.f, "%.0f");
    SliderRow(L, "aimdist", "Max distance", &g_cfg.aimDist, 5000.f, 300000.f, "%.0f uu");
    ToggleRow(L, "aimfovdraw", "Draw FOV circle", &g_cfg.fovCircle);
    {
        char nm[56];
        BindFullBuf(BIND_AIM, nm, sizeof(nm));
        char b[80];
        snprintf(b, sizeof(b), "%s  ·  %s", g_cfg.aimEnabled ? "on" : "off", nm);
        InfoCard(L, "gate right now", b, AimGate() ? T.good : T.faint);
    }
}

static void TabTrig(Lay& L)
{
    int on, tot;
    CountOn({ g_cfg.trigEnabled, g_cfg.rapidFire }, on, tot);
    if (SectionH(L, "trig_core", "AUTO FIRE", on, tot, 4))
    {
        ToggleRow(L, "trigon", "Enable trigger", &g_cfg.trigEnabled);
        BindRow(L, BIND_TRIG);
        ToggleRow(L, "rapidfire", "Rapid fire (45 ms)", &g_cfg.rapidFire);
        SliderRow(L, "trigdelay", "Delay between shots", &g_cfg.trigDelay, 30.f, 500.f, "%.0f ms");
        SliderRow(L, "trigfov", "Radius under the crosshair", &g_cfg.trigFov, 10.f, 200.f, "%.0f px");
    }
    SectionH(L, "trig_how", "HOW IT FIRES", 0, 0, 4);
    Note(L, "Fires when a valid target sits inside the radius under the crosshair.");
    Note(L, "With no key of its own, the trigger follows the aimbot key.");
    Note(L, "Holding physical LMB = your own shot; the trigger never injects on top.");
    {
        char nm[56];
        BindFullBuf(BIND_TRIG, nm, sizeof(nm));
        char b[80];
        snprintf(b, sizeof(b), "%s  ·  %s", g_cfg.trigEnabled ? "on" : "off", nm);
        InfoCard(L, "gate right now", b, TrigGate() ? T.good : T.faint);
    }
    {
        char b[64];
        snprintf(b, sizeof(b), "%.0f ms  ·  %.0f px", g_cfg.trigDelay, g_cfg.trigFov);
        InfoCard(L, "fire window", b, T.dim);
    }
}

static void TabBinds(Lay& L)
{
    SectionH(L, "bind_all", "GLOBAL HOTKEYS", 0, 0, 5);
    Note(L, "They fire with the game focused, with another app in front, and with the menu open.");
    Note(L, "Click a keycap to capture. ESC cancels. Hold CTRL/SHIFT/ALT as you release the key.");
    L.y += UPX(6.f);

    for (int g = 0; g < GRP_COUNT; ++g)
    {
        int n = 0, on = 0;
        for (int i = 0; i < BIND_COUNT; ++i)
        {
            if (g_bindTable[i].group != g) continue;
            ++n;
            if (g_bindTable[i].vk && *g_bindTable[i].vk > 0) ++on;
        }
        SectionH(L, kGroupName[g], kGroupName[g], on, n, 5);
        for (int i = 0; i < BIND_COUNT; ++i) if (g_bindTable[i].group == g) BindRow(L, i);
        L.y += UPX(4.f);
    }

    if (g_bindConflict[0])
    {
        const ImVec2 a(L.x + UPX(10.f), L.y), b(L.r - UPX(10.f), L.y + UPX(30.f));
        if (InView(L, a.y, 30.f))
        {
            Cham(L.dl, a, b, UPX(6.f), CH_ALL, WithA(T.warn, .12f), WithA(T.warn, .6f));
            L.dl->AddRectFilled(ImVec2(a.x, a.y + UPX(6.f)), ImVec2(a.x + UPX(3.f), b.y - UPX(6.f)), T.warn, 1.f);
            Txt(L.dl, T.text, UPX(11.f), ImVec2(a.x + UPX(12.f), a.y + UPX(8.f)), LerpC(T.warn, T.ink, .3f),
                g_bindConflict);
        }
        L.y += UPX(34.f);
    }

    SectionH(L, "bind_input", "INPUT", 0, 0, 6);
    {
        char b[80];
        snprintf(b, sizeof(b), "%s   edges hook=%d polling=%d",
                 g_kbHook ? "global hook" : "polling only", g_kbHookHits, g_fallbackHits);
        InfoCard(L, "key source", b, g_kbHook ? T.good : T.warn);
    }
    {
        char b[64];
        snprintf(b, sizeof(b), "%ls", IntegrityName(IntegrityHere()));
        InfoCard(L, "process elevation", b,
                 IntegrityHere() >= SECURITY_MANDATORY_HIGH_RID ? T.good : T.warn);
    }
    {
        char b[64];
        int held = 0;
        for (int i = 0; i < 256; ++i) if (g_keysDown[i]) ++held;
        snprintf(b, sizeof(b), "%d key%s down right now", held, held == 1 ? "" : "s");
        InfoCard(L, "keyboard state", b, held ? T.accent : T.dim);
    }
    L.y += UPX(6.f);
    {
        const float bw = ((L.r - L.x) - UPX(28.f) - UPX(14.f)) * .5f;
        if (PremiumBtn(L.dl, "rebindDefault", ImVec2(L.x + UPX(14.f), L.y),
                       ImVec2(L.x + UPX(14.f) + bw, L.y + UPX(34.f)), "RESTORE KEYS", false))
        {
            for (int i = 0; i < BIND_COUNT; ++i)
            {
                if (g_bindTable[i].vk) *g_bindTable[i].vk = g_bindTable[i].def;
                g_bindMods[i] = 0;
                if (g_bindTable[i].gate) g_bindMode[i] = ACT_HOLD;
                g_latched[i] = false;
            }
            RefreshBindConflicts();
            MarkDirty();
            MarkBindDirty();
            Toast("hotkeys back to default");
        }
        if (PremiumBtn(L.dl, "clearBinds", ImVec2(L.x + UPX(14.f) + bw + UPX(14.f), L.y),
                       ImVec2(L.r - UPX(14.f), L.y + UPX(34.f)), "CLEAR OPTIONAL", true))
        {
            for (int i = 0; i < BIND_COUNT; ++i)
            {
                if (!g_bindTable[i].clearable) continue;      // menu e saida ficam com tecla
                if (g_bindTable[i].vk) *g_bindTable[i].vk = 0;
                g_bindMods[i] = 0;
                if (g_bindTable[i].gate) { g_bindMode[i] = ACT_HOLD; g_latched[i] = false; }
            }
            RefreshBindConflicts();
            MarkDirty();
            MarkBindDirty();
            Toast("aim, trigger, ESP and HUD left without a key");
        }
        L.y += UPX(42.f);
    }
}

static void TabStatus(Lay& L, const Snapshot& s)
{
    ImDrawList* dl = L.dl;
    SectionH(L, "st_health", "OVERLAY HEALTH", 0, 0, 6);
    {
        char b[48];
        snprintf(b, sizeof(b), "%s  ·  %d targets", s.inMatch ? "in match" : "out of match",
                 (int)s.players.size());
        InfoCard(L, "state", b, s.inMatch ? T.good : T.warn);
    }
    {
        char b[48];
        snprintf(b, sizeof(b), "%.1f ms  ·  %.0f fps", s.cycleMs, g_fps);
        InfoCard(L, "read + draw", b, s.cycleMs < 8.f ? T.good : T.bad);
    }
    {
        char b[64];
        snprintf(b, sizeof(b), "%.2f ms  ·  %d cmds  ·  %d vtx", g_menuMs, g_menuCmds, g_menuVtx);
        InfoCard(L, "this panel cost", b, g_menuMs < 1.5f ? T.good : T.warn);
    }
    {
        char b[64];
        snprintf(b, sizeof(b), "%llu reads  ·  %llu fails", (unsigned long long)s.reads,
                 (unsigned long long)s.fails);
        InfoCard(L, "driver", b, s.fails == 0 ? T.dim : T.warn);
    }
    InfoCard(L, "reader stage", s.stage[0] ? s.stage : "-", s.camOk ? T.good : T.bad);
    {
        char b[64];
        snprintf(b, sizeof(b), "mode %d  ·  %d bones  ·  stride 0x%X", g_off.bonesMode, g_off.boneCount,
                 g_off.cstStride);
        InfoCard(L, "measured skeleton", b, g_off.boneCount ? T.good : T.faint);
    }

    SectionH(L, "st_off", "RESOLVED OFFSETS", 0, 0, 2);
    {
        auto hex = [](int v, char* out, size_t n) {
            if (v > 0) snprintf(out, n, "0x%X", v);
            else if (v == 0) snprintf(out, n, "0");
            else snprintf(out, n, "searching");
        };
        const char* names[9] = { "PlayerArray", "PS->pawn", "PS->name", "PS->time", "PS->alive", "pawn->root",
                                 "actor->comps", "Mesh->transforms", "health" };
        const int vals[9] = { g_off.psArray, g_off.psPawn, g_off.psName, g_off.psTeam, g_off.psAlive,
                              g_off.pawnRoot, g_off.compListOff, g_off.meshCst,
                              g_off.hpCls.empty() ? -1 : g_off.hpCur };
        for (int i = 0; i < 9; ++i)
        {
            char v[24];
            hex(vals[i], v, sizeof(v));
            const ImU32 c = vals[i] > 0 ? T.good : (vals[i] == 0 ? T.faint : T.warn);
            if (InView(L, L.y, UPX(17.f)))
            {
                Txt(dl, T.mono, UPX(11.f), ImVec2(L.x + UPX(14.f), L.y), T.dim, names[i]);
                Txt(dl, T.mono, UPX(11.f), ImVec2(L.x + UPX(180.f), L.y), c, v);
                dl->AddLine(ImVec2(L.x + UPX(14.f), L.y + UPX(15.f)), ImVec2(L.r - UPX(14.f), L.y + UPX(15.f)),
                            WithA(T.edge, .2f), 1.f);
            }
            L.y += UPX(17.f);
        }
        char extra[96];
        snprintf(extra, sizeof(extra), "FNamePool: %s   links: %d/%d actors", g_namesOk ? "active" : "NOT resolved",
                 (int)g_links.size(), g_linksScanned);
        Note(L, extra);
        L.y += UPX(4.f);
    }

    SectionH(L, "st_radar", "TARGETS ON THE RADAR", 0, 0, 0);
    {
        int shown = 0;
        for (const auto& p : s.players)
        {
            if (shown++ > 14) break;
            const float rowY = L.y, rh = UPX(23.f);
            if (!InView(L, rowY, rh)) { L.y += rh + UPX(1.f); continue; }
            const ImU32 col = !p.alive ? Col(g_colDead)
                            : p.self ? Col(g_colSelf)
                            : (p.enemy ? Col(g_colEnemy) : Col(g_colMate));
            Cham(dl, ImVec2(L.x + UPX(10.f), rowY), ImVec2(L.r - UPX(10.f), rowY + rh), UPX(5.f), CH_ALL,
                 WithA(T.panelLo, .8f));
            dl->AddRectFilled(ImVec2(L.x + UPX(10.f), rowY + UPX(5.f)), ImVec2(L.x + UPX(12.5f), rowY + UPX(18.f)),
                              col, 1.f);
            const char* who = p.name[0] ? p.name : (p.heroName.empty() ? "(unnamed)" : p.heroName.c_str());
            Txt(dl, T.text, UPX(11.5f), ImVec2(L.x + UPX(20.f), rowY + UPX(6.f)),
                p.posOk ? T.ink : T.faint, who);
            char d[24];
            snprintf(d, sizeof(d), "%.0fm", p.dist / 100.0);
            Txt(dl, T.mono, UPX(10.5f), ImVec2(L.r - UPX(150.f), rowY + UPX(6.f)),
                p.posOk ? T.dim : T.faint, d);
            if (p.hp >= 0.f && p.hpMax > 0.f)
            {
                const float k = Clf(p.hp / p.hpMax, 0.f, 1.f);
                const ImU32 hc = k > .55f ? T.good : (k > .25f ? T.warn : T.bad);
                Meter(dl, ImVec2(L.r - UPX(130.f), rowY + UPX(7.f)), ImVec2(L.r - UPX(44.f), rowY + UPX(14.f)), k, hc);
                char hp[16];
                snprintf(hp, sizeof(hp), "%.0f", p.hp);
                Txt(dl, T.mono, UPX(10.5f), ImVec2(L.r - UPX(38.f), rowY + UPX(6.f)), T.dim, hp);
            }
            else
            {
                Txt(dl, T.mono, UPX(10.f), ImVec2(L.r - UPX(128.f), rowY + UPX(6.f)), T.faint,
                    p.alive ? "health not replicated" : "out of combat");
            }
            L.y += rh + UPX(1.f);
        }
        if (s.players.empty()) Note(L, "no player in the array - the ESP draws once the match starts");
    }
    L.y += UPX(10.f);
    {
        const float bw = ((L.r - L.x) - UPX(28.f) - UPX(14.f)) * .5f;
        if (PremiumBtn(dl, "rescanner", ImVec2(L.x + UPX(14.f), L.y), ImVec2(L.x + UPX(14.f) + bw, L.y + UPX(34.f)),
                       "RE-RESOLVE OFFSETS", false))
        {
            g_off.psArray = g_off.psPawn = g_off.psName = g_off.psTeam = g_off.psAlive = g_off.psHero = -1;
            g_off.pawnRoot = -1;
            g_off.nameCursor = g_off.teamCursor = 0x300;
            g_off.bonesTried = false;
            g_off.bonesFails = 0;
            g_off.compListOff = -1;
            g_off.meshCls.clear();
            g_off.meshCst = -1;
            g_off.bonesMode = 0;
            g_off.boneCount = 0;
            g_off.skPtr = 0;
            g_parts.clear();
            g_clsCache.clear();
            g_hitLogged = false;
            g_off.hpTried = false;
            g_off.hpCls.clear();
            g_trees.clear();
            Toast("offsets are being searched again");
        }
        if (PremiumBtn(dl, "saveNow", ImVec2(L.x + UPX(14.f) + bw + UPX(14.f), L.y),
                       ImVec2(L.r - UPX(14.f), L.y + UPX(34.f)), "SAVE NOW", true))
        {
            g_cfgDirty = false;
            g_bindDirty = false;
            SaveCfg();
            SaveBindsFile();
            Toast("config written to marvel-esp.ini");
        }
        L.y += UPX(42.f);
    }
}

// ---------------------------------------------------------------------------
// janela
// ---------------------------------------------------------------------------
static const int kTabCount = 7;
static const char* kTabName[kTabCount] = { "ESP", "VISUALS", "DATA", "AIMBOT", "TRIGGER", "HOTKEYS", "STATUS" };
static const char* kTabHint[kTabCount] = { "box, skeleton, range", "palette and chams", "what the card shows",
                                           "aim assist", "auto-fire", "keys and modifiers",
                                           "live diagnostics" };
// 0 = VISUAL, 1 = COMBAT, 2 = SYSTEM
static const int kTabGroup[kTabCount] = { 0, 0, 0, 1, 1, 2, 2 };
static const char* kTabGroupName[3] = { "VISUAL", "COMBAT", "SYSTEM" };

static int g_tab = 0;
static float g_scroll[kTabCount];

static LARGE_INTEGER g_qpcF = { 0, 0 };

// arte de fundo: cobre o retangulo mantendo a proporcao e morre no alpha do
// tint. Sem textura carregada (ficheiro ausente) nao desenha nada e o menu
// continua o mesmo — a arte e opcional por design.
static void ArtCover(ImDrawList* dl, ImVec2 a, ImVec2 b, ID3D11ShaderResourceView* tex, int tw, int th,
                     ImU32 tint)
{
    if (!tex || tw <= 0 || th <= 0) return;
    const float rw = b.x - a.x, rh = b.y - a.y;
    if (rw <= 1.f || rh <= 1.f) return;
    const float sc = MaxF(rw / (float)tw, rh / (float)th);
    const float dw = (float)tw * sc, dh = (float)th * sc;
    const ImVec2 p0(a.x - (dw - rw) * .5f, a.y - (dh - rh) * .5f);
    dl->AddImage((ImTextureID)(uintptr_t)tex, p0, ImVec2(p0.x + dw, p0.y + dh), ImVec2(0.f, 0.f), ImVec2(1.f, 1.f),
                 tint);
}

static void DrawMenu(const Snapshot& s, float fps)
{
    g_fps = fps;
    if (!g_menuOpen) { FlushDirty(); return; }

    const float CUT = UPX(14.f), PAD = UPX(16.f), SW = UPX(196.f), HH = UPX(76.f), FH = UPX(40.f);
    const float W = MinF(UPX(900.f), (float)g_w - UPX(24.f));
    const float H = MinF(UPX(566.f), (float)g_h - UPX(24.f));
    if (W < UPX(430.f) || H < UPX(320.f)) { FlushDirty(); return; }

    if (!g_menuPlaced && g_w > 0)
    {
        const float x = Clf(g_w * .5f - W * .5f, UPX(6.f), (float)g_w - W - UPX(6.f));
        const float y = Clf(g_h * .5f - H * .5f, UPX(6.f), (float)g_h - H - UPX(6.f));
        ImGui::SetNextWindowPos(ImVec2(x, y), ImGuiCond_Always);
        g_menuPlaced = true;
    }
    ImGui::SetNextWindowSize(ImVec2(W, H), ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    const ImGuiWindowFlags fl = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBringToFrontOnFocus;
    if (!ImGui::Begin("##marvelMenu", nullptr, fl))
    {
        ImGui::End();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        FlushDirty();
        return;
    }

    if (g_qpcF.QuadPart == 0) QueryPerformanceFrequency(&g_qpcF);
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = ImGui::GetWindowPos();
    const ImVec2 B(o.x + W, o.y + H);

    // corpo: chassis arredondado com a moldura vermelha do mockup
    WindowFrame(dl, o, B, CUT, T.red);
    Cham(dl, o, B, CUT, CH_ALL, T.bg);

    dl->PushClipRect(o, B, true);
    ArtCover(dl, o, B, g_texMenuBg, g_texMenuBgW, g_texMenuBgH, IM_COL32(255, 255, 255, 176));

    // faixa do cabecalho
    ChamGrad(dl, o, ImVec2(B.x, o.y + HH), CUT, CH_ALL, WithA(T.panelHi, .82f), WithA(T.panelLo, .92f), true, 3);
    dl->AddLine(ImVec2(o.x, o.y + HH - .5f), ImVec2(B.x, o.y + HH - .5f), WithA(T.edge, .95f), 1.f);
    dl->AddRectFilled(ImVec2(o.x, o.y), ImVec2(o.x + UPX(150.f), o.y + UPX(2.5f)), T.red, 1.f);

    // emblema + lockup do jogo
    const ImVec2 ea(o.x + PAD, o.y + UPX(17.f)), eb(ea.x + UPX(42.f), ea.y + UPX(42.f));
    RivalsMark(dl, ea, eb, UPX(9.f));

    const float wx = eb.x + UPX(14.f);
    const float mbx = UPX(10.5f), mtr = UPX(1.15f);
    const float mtw = TWsp(T.display, mbx, "MARVEL", mtr);
    const ImVec2 ma(wx, o.y + UPX(9.f)), mb(ma.x + mtw + UPX(15.f), ma.y + UPX(17.f));
    Cham(dl, ma, mb, UPX(4.f), CH_ALL, T.red);
    TxtSp(dl, T.display, mbx, ImVec2(ma.x + UPX(7.5f), ma.y + UPX(2.8f)), IM_COL32(255, 255, 255, 246), "MARVEL", mtr);
    const float rpx = UPX(19.f), rtr = UPX(3.f);
    const float rtw = TWsp(T.display, rpx, "RIVALS", rtr);
    TxtSp(dl, T.display, rpx, ImVec2(wx - UPX(1.f), o.y + UPX(27.f)), T.ink, "RIVALS", rtr);
    const float subpx = UPX(9.5f), subtr = UPX(.7f);
    const char* tag = "PLAY SMARTER. WIN MORE.";
    const float tagw = TWsp(T.text, subpx, tag, subtr);
    TxtSp(dl, T.text, subpx, ImVec2(wx, o.y + UPX(49.f)), T.faint, tag, subtr);

    // divisor vermelho entre a marca e o titulo da aba
    const float dvx = wx + MaxF(MaxF(rtw, mb.x - wx), tagw) + UPX(22.f);
    dl->AddRectFilled(ImVec2(dvx, o.y + UPX(16.f)), ImVec2(dvx + UPX(2.f), o.y + HH - UPX(16.f)), T.red, 1.f);

    // breadcrumb: o titulo do cabecalho segue a aba ativa (nao e texto fixo)
    static char sub[96];
    snprintf(sub, sizeof(sub), "%s  /  %s", kTabGroupName[kTabGroup[g_tab]], kTabHint[g_tab]);
    const float tpx = dvx + UPX(20.f);
    TxtSp(dl, T.bold, UPX(15.f), ImVec2(tpx, o.y + UPX(19.f)), T.ink, kTabName[g_tab], UPX(2.6f));
    TxtSp(dl, T.text, subpx, ImVec2(tpx, o.y + UPX(43.f)), T.faint, sub, subtr);

    // badges de estado: apenas o que o build realmente sabe
    {
        float right = B.x - PAD;
        const char* stt = s.inMatch ? "IN MATCH" : (s.camOk ? "STANDBY" : "NO CAMERA");
        const ImU32 sc = s.inMatch ? T.good : (s.camOk ? T.warn : T.bad);
        const float tw2 = TWsp(T.bold, UPX(10.f), stt, UPX(.9f)) + UPX(22.f);
        Chip(dl, ImVec2(right - tw2 * .5f, o.y + UPX(27.f)), stt, sc);
        right -= tw2 + UPX(8.f);
        const char* se = g_cfg.espEnabled ? "ESP ON" : "ESP OFF";
        const float tw3 = TWsp(T.bold, UPX(10.f), se, UPX(.9f)) + UPX(22.f);
        Chip(dl, ImVec2(right - tw3 * .5f, o.y + UPX(27.f)), se, g_cfg.espEnabled ? T.cyan : T.faint);
    }

    // arrastar pelo cabecalho
    Hit("hdr", ImVec2(o.x + PAD + UPX(190.f), o.y), ImVec2(B.x - UPX(250.f), o.y + HH - UPX(20.f)));
    if (ImGui::IsItemHovered() && ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        ImVec2 np(o.x + ImGui::GetIO().MouseDelta.x, o.y + ImGui::GetIO().MouseDelta.y);
        np.x = Clf(np.x, 0.f, (float)g_w - W);
        np.y = Clf(np.y, 0.f, (float)g_h - H);
        ImGui::SetWindowPos(np, ImGuiCond_Always);
    }

    // sidebar: tres grupos, sete abas
    {
        float sy = o.y + HH + UPX(12.f);
        const float th = UPX(36.f);
        dl->AddLine(ImVec2(o.x + SW - .5f, o.y + HH), ImVec2(o.x + SW - .5f, B.y - FH), WithA(T.edge, .6f), 1.f);
        for (int i = 0; i < kTabCount; ++i)
        {
            if (i == 0 || kTabGroup[i] != kTabGroup[i - 1])
            {
                if (i > 0) sy += UPX(6.f);
                const char* gn = kTabGroupName[kTabGroup[i]];
                TxtSp(dl, T.bold, UPX(9.f), ImVec2(o.x + UPX(14.f), sy), T.faint, gn, UPX(1.6f));
                dl->AddLine(ImVec2(o.x + UPX(16.f) + TWsp(T.bold, UPX(9.f), gn, UPX(1.6f)), sy + UPX(5.f)),
                            ImVec2(o.x + SW - UPX(12.f), sy + UPX(5.f)), WithA(T.edge, .4f), 1.f);
                sy += UPX(15.f);
            }
            const ImVec2 a(o.x + UPX(8.f), sy), b(o.x + SW - UPX(8.f), sy + th);
            ImGui::PushID(i);
            const bool click = Hit("##tab", a, b);
            const float hov = AnimTo(ImGui::GetID("##tab"), ImGui::IsItemHovered() ? 1.f : 0.f);
            const float sk = AnimTo(ImGui::GetID("##tabsel"), g_tab == i ? 1.f : 0.f);
            ImGui::PopID();
            if (click && g_tab != i) { g_tab = i; g_pendingBind = -1; }
            const bool sel = g_tab == i;
            if (sk > .01f)
            {
                ChamGrad(dl, a, b, UPX(T.rad), CH_ALL, WithA(T.red, .34f * sk), WithA(T.panelHi, .10f * sk), true, 2);
                Cham(dl, a, b, UPX(T.rad), CH_ALL, IM_COL32(0, 0, 0, 0), WithA(T.red, .55f * sk));
                dl->AddRectFilled(ImVec2(a.x, a.y + UPX(8.f)), ImVec2(a.x + UPX(3.f), b.y - UPX(8.f)),
                                  WithA(T.red, sk), 1.f);
            }
            else if (hov > .01f)
                Cham(dl, a, b, UPX(T.rad), CH_ALL, WithA(T.panelHi, .5f * hov));
            TabGlyph(dl, i, ImVec2(a.x + UPX(19.f), (a.y + b.y) * .5f - UPX(8.f)), UPX(17.f),
                     sel ? T.red : LerpC(T.faint, T.dim, hov));
            TxtSp(dl, T.bold, UPX(12.f), ImVec2(a.x + UPX(46.f), (a.y + b.y) * .5f - UPX(7.f)),
                  sel ? T.ink : LerpC(T.dim, T.ink, .25f + .75f * hov), kTabName[i], UPX(1.5f));
            sy += th + UPX(4.f);
        }

        // marca no pe da sidebar, como no mockup
        const float by = B.y - FH - UPX(72.f);
        if (by > sy + UPX(6.f))
        {
            const ImVec2 ma(o.x + SW * .5f - UPX(17.f), by), mb(ma.x + UPX(34.f), ma.y + UPX(34.f));
            RivalsMark(dl, ma, mb, UPX(8.f));
            const char* bn = "MARVEL RIVALS", *bs = "EXTERNAL CHEAT";
            const float nw = TWsp(T.bold, UPX(10.5f), bn, UPX(1.9f)), sw = TWsp(T.text, UPX(8.5f), bs, UPX(1.6f));
            TxtSp(dl, T.bold, UPX(10.5f), ImVec2(o.x + (SW - nw) * .5f, by + UPX(38.f)), T.ink, bn, UPX(1.9f));
            TxtSp(dl, T.text, UPX(8.5f), ImVec2(o.x + (SW - sw) * .5f, by + UPX(53.f)), T.faint, bs, UPX(1.6f));
        }
    }

    // conteudo rolavel
    const float viewY0 = o.y + HH + UPX(12.f);
    const float viewY1 = B.y - FH - UPX(10.f);
    Lay L;
    L.dl = dl;
    L.x = o.x + SW + UPX(10.f);
    L.r = B.x - UPX(20.f);
    L.vy0 = viewY0;
    L.vy1 = viewY1;
    L.y = viewY0 - g_scroll[g_tab];

    dl->PushClipRect(ImVec2(L.x, viewY0 - UPX(2.f)), ImVec2(L.r + UPX(6.f), viewY1), true);
    // canais: 0 = fundos dos cartoes e a arte, 1 = linhas. Assim o fundo do
    // cartao pode ser pintado depois de saber a altura real do conteudo.
    g_secGlyph = g_tab;
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(0);
    ArtCover(dl, ImVec2(L.r - UPX(230.f), B.y - FH - UPX(230.f)), ImVec2(L.r + UPX(6.f), viewY1),
             g_texHero, g_texHeroW, g_texHeroH, IM_COL32(255, 255, 255, 150));
    dl->ChannelsSetCurrent(1);
    switch (g_tab)
    {
    case 0: TabEsp(L); break;
    case 1: TabLook(L); break;
    case 2: TabData(L); break;
    case 3: TabAim(L); break;
    case 4: TabTrig(L); break;
    case 5: TabBinds(L); break;
    default: TabStatus(L, s); break;
    }
    CardClose(dl, L.y + UPX(6.f));
    dl->ChannelsMerge();
    dl->PopClipRect();

    const float contentH = (L.y + g_scroll[g_tab]) - viewY0 + UPX(8.f);
    const float viewH = viewY1 - viewY0;
    const float maxScroll = MaxF(contentH - viewH, 0.f);
    if (ImGui::IsMouseHoveringRect(ImVec2(L.x, viewY0), ImVec2(L.r, viewY1)) && ImGui::GetIO().MouseWheel != 0.f)
        g_scroll[g_tab] = Clf(g_scroll[g_tab] - ImGui::GetIO().MouseWheel * UPX(54.f), 0.f, maxScroll);
    if (maxScroll > 0.f)
    {
        const float tx = B.x - UPX(10.f);
        dl->AddLine(ImVec2(tx, viewY0 + UPX(2.f)), ImVec2(tx, viewY1 - UPX(2.f)), WithA(T.edge, .4f), UPX(3.f));
        const float kh = MaxF(viewH * (viewH / contentH), UPX(30.f));
        const float ky = viewY0 + (viewH - kh) * (g_scroll[g_tab] / maxScroll);
        ChamGrad(dl, ImVec2(tx - UPX(2.5f), ky), ImVec2(tx + UPX(2.5f), ky + kh), UPX(2.5f), CH_ALL, T.redHi, T.red,
                 true, 3);
    }
    if (L.changed) MarkDirty();
    if (g_scroll[g_tab] > maxScroll) g_scroll[g_tab] = maxScroll;

    // toast: fica dentro da banda recortada e nunca sai da regiao do overlay
    if (g_toast[0] && (long)(GetTickCount() - g_toastUntil) < 0)
    {
        const float a = Clf((float)(g_toastUntil - GetTickCount()) / 700.f, 0.f, 1.f);
        const ImVec2 ta(L.x + UPX(6.f), viewY1 - UPX(30.f)), tb(L.r - UPX(10.f), viewY1 - UPX(6.f));
        ChamGrad(dl, ta, tb, UPX(9.f), CH_DIAG2, WithA(T.panelHi, .97f * a), WithA(T.panelLo, .97f * a), true, 2);
        Cham(dl, ta, tb, UPX(9.f), CH_DIAG2, IM_COL32(0, 0, 0, 0), WithA(T.gold, .75f * a));
        dl->AddRectFilled(ImVec2(ta.x, ta.y + UPX(7.f)), ImVec2(ta.x + UPX(3.f), tb.y - UPX(7.f)), WithA(T.gold, a),
                          1.f);
        Txt(dl, T.bold, UPX(11.5f), ImVec2(ta.x + UPX(13.f), ta.y + UPX(8.f)), WithA(T.ink, a), g_toast);
    }

    dl->PopClipRect();   // fim do recorte da janela

    // rodape: atalhos vivos + estagio do leitor
    dl->AddLine(ImVec2(o.x + CUT * .35f, B.y - FH - .5f), ImVec2(B.x - CUT * .35f, B.y - FH - .5f),
                WithA(T.edge, .75f), 1.f);
    {
        float x = o.x + UPX(18.f);
        const float yy = B.y - FH + UPX(7.f);
        const int hints[6] = { BIND_MENU, BIND_AIM, BIND_TRIG, BIND_ESP, BIND_HUD, BIND_EXIT };
        const char* whats[6] = { "menu", "aim", "trig", "ESP", "HUD", "exit" };
        for (int i = 0; i < 6; ++i)
        {
            const int bi = hints[i];
            char nm[40];
            BindFullBuf(bi, nm, sizeof(nm));
            const ImVec2 ks = KeyCapSize(nm);
            const bool act = BindActive(bi);
            if (x + ks.x > B.x - UPX(210.f)) break;
            KeyCap(dl, ImVec2(x + ks.x, yy + ks.y), ks, nm, act, bi == BIND_MENU && g_pendingBind >= 0);
            Txt(dl, T.text, UPX(10.5f), ImVec2(x + ks.x + UPX(6.f), yy + UPX(6.f)),
                act ? T.dim : T.faint, whats[i]);
            x += ks.x + UPX(6.f) + TW(T.text, UPX(10.5f), whats[i]) + UPX(12.f);
        }
        const char* sig = "RIVALS CHEAT";
        const float sw = TWsp(T.bold, UPX(10.f), sig, UPX(2.4f));
        Slashes(dl, ImVec2(o.x + W - PAD - sw - UPX(10.f), B.y - UPX(15.f)), UPX(11.f), UPX(5.f), UPX(1.6f),
                WithA(T.red, .8f), 3);
        TxtSp(dl, T.bold, UPX(10.f), ImVec2(B.x - PAD - sw, B.y - UPX(15.f) - UPX(6.f)), T.faint, sig, UPX(2.4f));
    }

    // telemetria do proprio painel: custo real em ms, cmds e vertices
    {
        const ImDrawList* wl = ImGui::GetWindowDrawList();
        g_menuCmds = (int)wl->CmdBuffer.Size;
        g_menuVtx = (int)wl->VtxBuffer.Size;
    }
    ImGui::End();
    LARGE_INTEGER t1;
    QueryPerformanceCounter(&t1);
    const double ms = g_qpcF.QuadPart > 0 ? (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)g_qpcF.QuadPart
                                          : 0.0;
    g_menuMs += ((float)ms - g_menuMs) * .12f;

    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    FlushDirty();
}

// ---------------------------------------------------------------------------
// fontes
// ---------------------------------------------------------------------------
static ImFont* AddFontSafe(const char* path, float px, int oversampleH)
{
    if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) return nullptr;
    ImFontConfig cfg;
    cfg.OversampleH = oversampleH;
    cfg.OversampleV = 1;
    cfg.PixelSnapH = oversampleH < 2 ? 1u : 0u;
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path, px, &cfg);
}

static void InitFonts(int gameH)
{
    ImGuiIO& io = ImGui::GetIO();
    T.s = Clf((float)(gameH > 0 ? gameH : 720) / 720.f, .80f, 1.10f);
    T.display = AddFontSafe("C:\\Windows\\Fonts\\bahnschrift.ttf", UPX(23.f), 2);
    T.text = AddFontSafe("C:\\Windows\\Fonts\\segoeui.ttf", UPX(14.f), 2);
    T.bold = AddFontSafe("C:\\Windows\\Fonts\\segoeuib.ttf", UPX(14.f), 2);
    T.mono = AddFontSafe("C:\\Windows\\Fonts\\consola.ttf", UPX(11.5f), 1);
    T.monoB = AddFontSafe("C:\\Windows\\Fonts\\consolab.ttf", UPX(11.5f), 1);
    if (!T.display) T.display = io.Fonts->AddFontDefault();
    if (!T.text) T.text = T.display;
    if (!T.bold) T.bold = T.text;
    if (!T.mono) T.mono = T.text;
    if (!T.monoB) T.monoB = T.mono;
    io.FontDefault = T.text;
    L("fontes rivals: display=%d ui=%d bold=%d mono=%d monoB=%d escala=%.2f\n",
      (int)(T.display != io.FontDefault), (int)(T.text != nullptr), (int)(T.bold != T.text),
      (int)(T.mono != T.text), (int)(T.monoB != T.mono), T.s);
}

static void NewFrame(float dt)
{
    T.dt = Clf(dt, 0.f, 0.1f);
    T.t += T.dt;
    T.s = Clf((float)(g_h > 0 ? g_h : 720) / 720.f, .80f, 1.10f);
}

}  // namespace ui
