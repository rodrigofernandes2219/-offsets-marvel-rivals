// probe_offaudit.cpp — auditorio COMPLETO de offsets contra a build viva.
//
//   1. globais: pattern scan / cache multi-build via mrv::au (GWorld, NamePool)
//   2. desce a cadeia REAL do processo (world -> level -> gameinstance ->
//      localplayer -> pc -> camera -> pawn -> mesh -> playerstate -> ASC) e
//      CONFERE cada constante do offsets.hpp contra a memoria de agora
//   3. o que nao bate e re-derivado estruturalmente (classe decodificada do
//      objeto vivo, forma de TArray, FString, FVector/FRotator) e reportado
//      MOVIDO +0xheader -> +0xvivo
//   4. tabela na saida + offset_audit.txt
//
// Uso: probe_offaudit.exe [--loop]   -- o ESP nao pode estar rodando junto
// (o driver so aceita um cliente de CMD_INIT por vez).
#include <Windows.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <string>
#include <vector>
#include <algorithm>
#include "comm.hpp"
#include "offsets.hpp"
#include "auto_update.hpp"

static uintptr_t g_base = 0;

static bool PtrOk(uintptr_t v) { return mrv::comm::is_valid(v) && (v >> 40) != 0x7FF6; }
static bool HeapPtr(uintptr_t v) { return v > 0x10000000ull && v < 0x7FFFFFFFFFFFull && (v & 7ull) == 0; }

static bool RB(uintptr_t a, void* buf, DWORD size)
{
    return PtrOk(a) && mrv::comm::read_buf(a, buf, size);
}

// Le ate span bytes parando no primeiro chunk morto: um objeto UE raramente
// termina numa pagina mapeada, e pedir 0x6000 de um ASC de 0x4000 faria a
// leitura INTEIRA falhar (medido no vivo).
static DWORD RB_upto(uintptr_t a, unsigned char* blk, DWORD span)
{
    if (!PtrOk(a)) return 0;
    DWORD got = 0;
    while (got < span)
    {
        const DWORD n = (span - got < 0x200) ? (span - got) : 0x200;
        if (!mrv::comm::read_buf(a + got, blk + got, n)) break;
        got += n;
    }
    return got;
}

static unsigned char GetScalarU8(uintptr_t o, long long off)
{
    unsigned char v = 0xFF;
    if (o && off >= 0) mrv::comm::try_read<unsigned char>(o + (uintptr_t)off, v);
    return v;
}
static int32_t GetScalarI32(uintptr_t o, long long off)
{
    int32_t v = 0x7FFFFFFF;
    if (o && off >= 0) mrv::comm::try_read<int32_t>(o + (uintptr_t)off, v);
    return v;
}
static float GetScalarF32(uintptr_t o, long long off)
{
    float v = 0.f;
    if (o && off >= 0) mrv::comm::try_read<float>(o + (uintptr_t)off, v);
    return v;
}

// ---------------------------------------------------------------- FNamePool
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

static std::string NameAt(uintptr_t where)
{
    uint32_t w[2] = {};
    if (!RB(where, w, sizeof(w))) return "";
    std::string s;
    if (!EntryStr(EntryAddr((int32_t)w[0]), (int32_t)w[0], s)) return "";
    if (w[1] > 0 && w[1] < 0x100000u) s += "_" + std::to_string((long long)(w[1] - 1));
    return s;
}

static std::string ClassName(uintptr_t o)
{
    uintptr_t cls = 0;
    if (!o || !mrv::comm::try_read<uintptr_t>(o + 0x10, cls) || !PtrOk(cls)) return "";
    return NameAt(cls + 0x18);
}

static void DbgCls(const char* tag, uintptr_t o)
{
    if (!o) { printf("[DBG] %s: objeto 0 (pai ausente)\n", tag); return; }
    unsigned char h[0x38] = {};
    if (!RB(o, h, sizeof(h))) { printf("[DBG] %s: leitura de 0x%llX falhou\n", tag, (unsigned long long)o); return; }
    printf("[DBG] %s @0x%llX own='%s':", tag, (unsigned long long)o, NameAt(o + 0x18).c_str());
    for (int i = 0; i < 7; ++i) { unsigned long long v = 0; memcpy(&v, h + i * 8, 8); printf(" +0x%02X=%llX", i * 8, v); }
    printf("\n");
    for (int off = 0x08; off <= 0x28; off += 8)
    {
        uintptr_t cls = 0;
        if (off + 8 <= (int)sizeof(h)) memcpy(&cls, h + off, 8);
        if (!PtrOk(cls)) continue;
        printf("[DBG]   cls@+0x%X = 0x%llX", off, (unsigned long long)cls);
        bool any = false;
        for (int no = 0x10; no <= 0x30; no += 8)
        {
            const std::string s = NameAt(cls + no);
            if (!s.empty()) { printf(" nome+0x%X='%s'", no, s.c_str()); any = true; }
        }
        if (!any) printf(" (nome nao decodifica)");
        printf("\n");
    }
}

static bool InitNamePool(uintptr_t base)
{
    uintptr_t rvas[] = { Off::NamePool, Off::NamePool - 8, Off::NamePool - 0x10 };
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
        const uintptr_t arr = base + rva + 0x10;
        const int nn = (int)maxIdx + 1;
        std::vector<uintptr_t> blocks(nn, 0);
        int valid = 0;
        for (int at = 0; at < nn; at += 64)
        {
            const int n = std::min(64, nn - at);
            std::vector<unsigned char> raw((size_t)n * 8, 0);
            if (!RB(arr + (uintptr_t)at * 8, raw.data(), (DWORD)raw.size())) break;
            for (int i = 0; i < n; ++i)
            {
                uintptr_t v = 0; memcpy(&v, raw.data() + i * 8, 8);
                blocks[at + i] = v;
                if (PtrOk(v)) ++valid;
            }
        }
        if (valid < 2) continue;
        g_blocks = std::move(blocks);
        g_namesOk = true;
        printf("nomepool: RVA 0x%X ok (%d blocos, %d ponteiros validos)\n", (unsigned)rva, nn, valid);
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ relatorio
enum St { Z_OK = 0, Z_MOVIDO, Z_SEM, Z_RUIM };
struct Row { std::string nome, hdr, got; int st; std::string nota; };
static std::vector<Row> g_rows;
static const char* const kSt[] = { "OK", "MOVIDO", "SEM-AMOSTRA", "RUIM" };

static std::string hexa(long long v)
{
    if (v < 0) return "-";
    char b[32]; snprintf(b, sizeof b, "0x%llX", (unsigned long long)v);
    return b;
}

static void addRow(const std::string& nome, long long hdr, long long got, int st, const std::string& nota)
{
    g_rows.push_back({ nome, hexa(hdr), hexa(got), st, nota });
}

static void cmpOff(const std::string& nome, long long hdr, long long got, const std::string& nota)
{
    if (got < 0) addRow(nome, hdr, -1, Z_SEM, nota);
    else if (got == hdr) addRow(nome, hdr, got, Z_OK, nota);
    else addRow(nome, hdr, got, Z_MOVIDO, nota);
}

// ------------------------------------------------------------------- finders
static bool clsMatches(const std::string& cn, const char* sub)
{
    if (cn.empty()) return false;
    return !sub || !*sub || cn.find(sub) != std::string::npos;
}

static bool ptrClassAt(uintptr_t obj, long long off, const char* sub, uintptr_t* out)
{
    if (off < 0) return false;
    uintptr_t v = 0;
    if (!mrv::comm::try_read<uintptr_t>(obj + (uintptr_t)off, v) || !HeapPtr(v)) return false;
    const std::string cn = ClassName(v);
    if (!clsMatches(cn, sub)) return false;
    if (out) *out = v;
    return true;
}

static std::vector<long long> findAllByClass(uintptr_t obj, const char* sub, int span)
{
    std::vector<long long> out;
    std::vector<unsigned char> blk((size_t)span, 0);
    const int have = (int)RB_upto(obj, blk.data(), (DWORD)span);
    for (int o = 0; o + 8 <= have && (int)out.size() < 8; o += 8)
    {
        uintptr_t v = 0; memcpy(&v, blk.data() + o, 8);
        if (!HeapPtr(v)) continue;
        if (!clsMatches(ClassName(v), sub)) continue;
        out.push_back(o);
    }
    return out;
}

static bool tarrayAt(uintptr_t obj, long long off, uintptr_t* data, int32_t* num,
                     const char* elSub, int32_t lo, int32_t hi)
{
    if (off < 0) return false;
    uintptr_t d = 0; int32_t n = 0, m = 0;
    if (!mrv::comm::try_read<uintptr_t>(obj + (uintptr_t)off, d) || !HeapPtr(d)) return false;
    mrv::comm::try_read<int32_t>(obj + (uintptr_t)off + 8, n);
    mrv::comm::try_read<int32_t>(obj + (uintptr_t)off + 12, m);
    if (n < lo || n > hi || m < n) return false;
    if (elSub && *elSub)
    {
        uintptr_t e0 = 0;
        if (!mrv::comm::try_read<uintptr_t>(d, e0) || !HeapPtr(e0)) return false;
        if (!clsMatches(ClassName(e0), elSub)) return false;
    }
    if (data) *data = d; if (num) *num = n;
    return true;
}

static std::vector<long long> findAllTarray(uintptr_t obj, const char* elSub, int32_t lo, int32_t hi,
                                            int span, uintptr_t* data, int32_t* num)
{
    std::vector<long long> out;
    std::vector<unsigned char> blk((size_t)span, 0);
    const int have = (int)RB_upto(obj, blk.data(), (DWORD)span);
    for (int o = 0; o + 0x18 <= have && (int)out.size() < 8; o += 8)
    {
        uintptr_t d = 0; int32_t n = 0, m = 0;
        memcpy(&d, blk.data() + o, 8);
        memcpy(&n, blk.data() + o + 8, 4);
        memcpy(&m, blk.data() + o + 12, 4);
        if (n < lo || n > hi || m < n || !HeapPtr(d)) continue;
        if (elSub && *elSub)
        {
            uintptr_t e0 = 0;
            if (!mrv::comm::try_read<uintptr_t>(d, e0) || !HeapPtr(e0)) continue;
            if (!clsMatches(ClassName(e0), elSub)) continue;
        }
        out.push_back(o);
        if (data) *data = d; if (num) *num = n;
    }
    return out;
}

static bool vec3At(uintptr_t obj, long long off, double v[3])
{
    if (off < 0) return false;
    unsigned char b[24] = {};
    if (!RB(obj + (uintptr_t)off, b, sizeof(b))) return false;
    for (int i = 0; i < 3; ++i) memcpy(&v[i], b + i * 8, 8);
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
    return std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]) < 5e6;
}

static bool fstringAt(uintptr_t obj, long long off, std::string& text)
{
    if (off < 0) return false;
    unsigned char h[0x18] = {};
    if (!RB(obj + (uintptr_t)off, h, sizeof(h))) return false;
    uintptr_t d = 0; int32_t n = 0, m = 0; uint32_t fl = 0;
    memcpy(&d, h, 8); memcpy(&n, h + 8, 4); memcpy(&m, h + 12, 4); memcpy(&fl, h + 16, 4);
    if (n < 2 || n > 64 || m < n || !HeapPtr(d)) return false;
    const bool wide = (fl & 0x10u) != 0;      // bit ECHAR_16 do flags do TArray
    std::vector<unsigned char> buf((size_t)n * (wide ? 2 : 1) + 4, 0);
    if (!RB(d, buf.data(), (DWORD)buf.size())) return false;
    std::string s;
    for (int i = 0; i + 1 < n; ++i)
    {
        const unsigned char c = wide ? buf[(size_t)i * 2] : buf[i];
        if (wide && buf[(size_t)i * 2 + 1]) { s.clear(); break; }
        if (c < 32 || c > 126) { s.clear(); break; }
        s += (char)c;
    }
    if (s.empty()) return false;
    text = s;
    return true;
}

// com o span aberto o class-walk acha varios candidatos da mesma classe; o certo
// costuma ser o unico que aponta de volta para o pai (Level.OwningWorld == mundo).
static size_t PickWithBackLink(uintptr_t parent, const std::vector<long long>& cand)
{
    if (!parent || cand.size() < 2) return 0;
    for (size_t i = 0; i < cand.size(); ++i)
    {
        uintptr_t v = 0;
        if (!mrv::comm::try_read<uintptr_t>(parent + (uintptr_t)cand[i], v) || !HeapPtr(v)) continue;
        unsigned char b[0x180] = {};
        if (!RB_upto(v, b, sizeof(b))) continue;
        for (int o = 0; o + 8 <= (int)sizeof(b); o += 8)
        {
            uintptr_t w = 0; memcpy(&w, b + o, 8);
            if (w == parent) return i;
        }
    }
    return 0;
}

// membro ponteiro: confere o header e DEVOLVE o objeto (ou 0 com a linha de
// SEM-AMOSTRA ja registrada).
static uintptr_t getPtr(uintptr_t obj, const std::string& label, long long hdrOff,
                        const char* clsSub, int span)
{
    if (!obj) { addRow(label, hdrOff, -1, Z_SEM, "amostra do pai ausente"); return 0; }
    uintptr_t v = 0;
    if (ptrClassAt(obj, hdrOff, clsSub, &v))
    {
        cmpOff(label, hdrOff, hdrOff, "classe '" + ClassName(v) + "'");
        return v;
    }
    const std::vector<long long> c = findAllByClass(obj, clsSub, span);
    if (c.empty())
    {
        addRow(label, hdrOff, -1, Z_SEM,
               std::string("nenhum ponteiro '") + (clsSub && *clsSub ? clsSub : "?") +
               "' em 0x0..0x" + hexa(span) + " de " + hexa(obj));
        return 0;
    }
    const size_t bi = PickWithBackLink(obj, c);
    uintptr_t gv = 0;
    mrv::comm::try_read<uintptr_t>(obj + (uintptr_t)c[bi], gv);
    std::string nota = "classe '" + ClassName(gv) + "' (re-derivado";
    if (c.size() > 1) nota += ", alternatives:" + [&]{ std::string t; for (size_t k = 1; k < c.size(); ++k) t += " " + hexa(c[k]); return t; }();
    nota += ")";
    cmpOff(label, hdrOff, c[bi], nota);
    return gv;
}

static uintptr_t getArray(uintptr_t obj, const std::string& label, long long hdrOff,
                          const char* elSub, int32_t lo, int32_t hi, int span, int32_t* numOut)
{
    if (numOut) *numOut = 0;
    if (!obj) { addRow(label, hdrOff, -1, Z_SEM, "amostra do pai ausente"); return 0; }
    uintptr_t d = 0; int32_t n = 0;
    if (tarrayAt(obj, hdrOff, &d, &n, elSub, lo, hi))
    {
        cmpOff(label, hdrOff, hdrOff, "num=" + std::to_string(n));
        if (numOut) *numOut = n;
        return d;
    }
    const std::vector<long long> c = findAllTarray(obj, elSub, lo, hi, span, &d, &n);
    if (c.empty())
    {
        addRow(label, hdrOff, -1, Z_SEM, "nenhum TArray dessa forma em 0x0..0x" + hexa(span) +
               " de " + hexa(obj));
        return 0;
    }
    cmpOff(label, hdrOff, c[0], "num=" + std::to_string(n) + " (re-derivado)");
    if (numOut) *numOut = n;
    return d;
}

static void getVec3(uintptr_t obj, const std::string& label, long long hdrOff, bool unitExpected)
{
    if (!obj) { addRow(label, hdrOff, -1, Z_SEM, "amostra do pai ausente"); return; }
    double v[3] = {};
    if (!vec3At(obj, hdrOff, v))
    {
        addRow(label, hdrOff, -1, Z_SEM, "nao le FVector3d (3 doubles) em 0x" + hexa(hdrOff));
        return;
    }
    char b[96]; snprintf(b, sizeof b, "(%.3f, %.3f, %.3f)", v[0], v[1], v[2]);
    if (unitExpected && (std::fabs(v[0] - 1.0) > 0.01 || std::fabs(v[1] - 1.0) > 0.01 ||
                         std::fabs(v[2] - 1.0) > 0.01))
        addRow(label, hdrOff, hdrOff, Z_RUIM, std::string("escala longe de 1: ") + b);
    else
        cmpOff(label, hdrOff, hdrOff, b);
}

static void getScalar(const std::string& label, uintptr_t obj, long long hdrOff,
                      const std::string& kind, double got, double lo, double hi,
                      const std::string& extra)
{
    if (!obj) { addRow(label, hdrOff, -1, Z_SEM, "amostra do pai ausente"); return; }
    char b[128];
    snprintf(b, sizeof b, "%s lido=%.2f", kind.c_str(), got);
    if (got < lo || got > hi) addRow(label, hdrOff, hdrOff, Z_RUIM, std::string(b) + " " + extra);
    else cmpOff(label, hdrOff, hdrOff, std::string(b) + " " + extra);
}

// ---------------------------------------------------------------- vida (ASC)
static void AuditHealthChain(uintptr_t actor, uintptr_t ascHint)
{
    uintptr_t asc = 0;
    if (!actor) { addRow("actor->ASC", (long long)Off::AbilitySystemComponent, -1, Z_SEM,
                         "sem actor de amostra (entrar numa partida)"); return; }
    asc = getPtr(actor, "actor->ASC", (long long)Off::AbilitySystemComponent, "AbilitySystem", 0x2000);
    if (!asc && ascHint) asc = ascHint;

    uintptr_t setData = 0; int32_t setN = 0;
    setData = getArray(asc, "ASC->SpawnedAttributes", (long long)Off::SpawnedAttributes,
                       "AttributeSet", 1, 16, 0x6000, &setN);
    if (!setData) return;

    uintptr_t set = 0; std::string setCls;
    for (int32_t i = 0; i < setN && i < 16; ++i)
    {
        uintptr_t s = 0;
        if (!mrv::comm::try_read<uintptr_t>(setData + (uintptr_t)i * 8, s) || !HeapPtr(s)) continue;
        const std::string cn = ClassName(s);
        if (cn.find("AttributeSet") == std::string::npos) continue;
        set = s; setCls = cn; break;
    }
    if (!set) { addRow("AttributeSet do set", -1, -1, Z_SEM, "nenhum ponteiro de AttributeSet legivel"); return; }

    std::vector<unsigned char> blk(0x800, 0);
    const int have = (int)RB_upto(set, blk.data(), 0x800);
    struct Pair { int o; float hb, hc, mb, mc; bool padZero; };
    std::vector<Pair> cands;
    for (int o = 0; o + 0x18 <= have; o += 4)
    {
        Pair p{}; p.o = o; p.padZero = true;
        memcpy(&p.hb, blk.data() + o, 4);
        memcpy(&p.hc, blk.data() + o + 4, 4);
        memcpy(&p.mb, blk.data() + o + 0x10, 4);
        memcpy(&p.mc, blk.data() + o + 0x14, 4);
        auto ok = [](float v) { return v == v && v >= 50.f && v <= 10000.f; };
        if (!ok(p.hb) || !ok(p.mb) || p.hc != p.hc || p.mc != p.mc) continue;
        if (p.mb < p.hb || p.hc > p.hb * 1.15f || p.mc > p.mb * 1.15f) continue;
        if (p.hc <= 0.f || p.mc <= 0.f) continue;
        for (int k = o + 8; k < o + 0x10; ++k) if (blk[(size_t)k]) { p.padZero = false; break; }
        cands.push_back(p);
        if ((int)cands.size() >= 6) break;
    }
    if (cands.empty())
    {
        addRow("set::Health/MaxHealth", (long long)Off::AttributeSetHealth, -1, Z_SEM,
               "'" + setCls + "': nenhum par Health+MaxHealth plausivel em 0x0..0x" + hexa(have));
        return;
    }
    size_t pick = 0;
    for (size_t k = 0; k < cands.size(); ++k) if (cands[k].padZero) { pick = k; break; }
    const Pair& q = cands[pick];
    char note[192];
    snprintf(note, sizeof note, "'%s' Health %.1f/%.1f Max %.1f/%.1f pad%s — %d candidatos",
             setCls.c_str(), q.hb, q.hc, q.mb, q.mc, q.padZero ? " zerado" : " NAO zerado",
             (int)cands.size());
    cmpOff("set::Health.Base", (long long)Off::AttributeSetHealth, q.o, note);
    cmpOff("set::Health.Current", (long long)Off::AttributeSetHealthCur, q.o + 4, note);
    cmpOff("set::MaxHealth.Base", (long long)Off::AttributeSetMaxHealth, q.o + 0x10, note);
    cmpOff("set::MaxHealth.Current", (long long)Off::AttributeSetMaxHealthCur, q.o + 0x14, note);
    addRow("ASC->LivingState", (long long)Off::ASC_LivingState, (long long)Off::ASC_LivingState, Z_SEM,
           "byte lido=" + std::to_string((int)std::min(255u, (unsigned)GetScalarU8(asc, Off::ASC_LivingState))) +
           " — precisa amostra de vivo/morto para confirmar");
}

// ------------------------------------------------------------------- passado
struct Chain
{
    uintptr_t world = 0, level = 0, gameInstance = 0, localPlayer = 0, pc = 0;
    uintptr_t camMgr = 0, pawn = 0, ps = 0, mesh = 0, root = 0, asc = 0, gameState = 0;
};

static uintptr_t FindCharacterActor(uintptr_t level)
{
    int32_t n = 0;
    const uintptr_t actors = getArray(level, "ULevel::Actors", (long long)Off::Actors,
                                      "", 4, 8192, 0x600, &n);
    if (!actors || n <= 0) return 0;
    const int lim = std::min<int>(n, 700);
    for (int i = 0; i < lim; ++i)
    {
        uintptr_t a = 0;
        if (!mrv::comm::try_read<uintptr_t>(actors + (uintptr_t)i * 8, a) || !HeapPtr(a)) continue;
        const std::string cn = ClassName(a);
        if (cn.find("Character") == std::string::npos && cn.find("Pawn") == std::string::npos) continue;
        uintptr_t v = 0;
        if (ptrClassAt(a, Off::PlayerState, "PlayerState", &v)) return a;
        if (ptrClassAt(a, Off::Mesh, "SkeletalMeshComponent", &v)) return a;
    }
    return 0;
}

static Chain WalkChain()
{
    Chain c;
    if (!mrv::comm::try_read<uintptr_t>(g_base + Off::GWorld, c.world) || !HeapPtr(c.world))
    {
        addRow("GWorld (RVA 0x" + hexa(Off::GWorld) + ")", -1, (long long)Off::GWorld, Z_RUIM,
               "o endereco nao contem ponteiro de UWorld — mundo carregado?");
        return c;
    }
    addRow("GWorld (RVA)", -1, (long long)Off::GWorld, Z_OK,
           "UWorld " + hexa(c.world) + " classe '" + ClassName(c.world) + "'");
    addRow("NamePool (RVA)", -1, (long long)Off::NamePool, g_namesOk ? Z_OK : Z_RUIM,
           g_namesOk ? "pool de nomes decode OK" : "decode de nomes FALHOU");

    DbgCls("UWorld", c.world);
    c.level = getPtr(c.world, "UWorld::PersistentLevel", (long long)Off::PersistentLevel, "Level", 0x2000);
    getArray(c.world, "UWorld::Levels", (long long)Off::Levels, "Level", 1, 64, 0x2000, nullptr);
    c.gameInstance = getPtr(c.world, "UWorld::OwningGameInstance", (long long)Off::OwningGameInstance,
                            "GameInstance", 0x2000);
    c.gameState = getPtr(c.world, "UWorld::GameState", (long long)Off::GameState, "GameState", 0x2000);
    DbgCls("GameState", c.gameState);
    DbgCls("GameInstance", c.gameInstance);

    int32_t lpN = 0;
    const uintptr_t lps = getArray(c.gameInstance, "UGameInstance::LocalPlayers",
                                   (long long)Off::LocalPlayers, "LocalPlayer", 1, 8, 0x800, &lpN);
    if (lps && lpN > 0) mrv::comm::try_read<uintptr_t>(lps, c.localPlayer);

    c.pc = getPtr(c.localPlayer, "ULocalPlayer::PlayerController", (long long)Off::PlayerController,
                  "Controller", 0x1000);
    if (c.pc)
    {
        getPtr(c.pc, "APlayerController::Player", (long long)Off::Player, "Player", 0x2000);
        c.pawn = getPtr(c.pc, "APlayerController::AcknowledgedPawn", (long long)Off::AcknowledgedPawn,
                        "Pawn", 0x2000);
        c.camMgr = getPtr(c.pc, "APlayerController::PlayerCameraManager",
                          (long long)Off::PlayerCameraManager, "CameraManager", 0x2000);
    }

    if (!c.pawn && c.level) c.pawn = FindCharacterActor(c.level);

    if (c.camMgr)
    {
        getPtr(c.camMgr, "APlayerCameraManager::ViewTarget", (long long)Off::ViewTarget, "", 0x900);
        const long long cc = Off::CameraCachePrivate;
        double loc[3] = {};
        if (vec3At(c.camMgr, cc + Off::POV + Off::POVLocation, loc))
        {
            char b[128];
            snprintf(b, sizeof b, "POV.Location=(%.1f, %.1f, %.1f)", loc[0], loc[1], loc[2]);
            cmpOff("CamCache::POV.Location", cc + Off::POV + Off::POVLocation,
                   cc + Off::POV + Off::POVLocation, b);
            const float fov = GetScalarF32(c.camMgr, cc + Off::POV + Off::POVFOV);
            if (fov >= 20.f && fov <= 170.f)
                cmpOff("CamCache::POV.FOV", cc + Off::POV + Off::POVFOV, cc + Off::POV + Off::POVFOV,
                       "fov lido=" + std::to_string(fov));
            else
                addRow("CamCache::POV.FOV", cc + Off::POV + Off::POVFOV, cc + Off::POV + Off::POVFOVF,
                       Z_MOVIDO, "fov nao float[3] em 0x30: lido=" + std::to_string(fov));
            double r[3] = {};
            if (vec3At(c.camMgr, cc + Off::POV + Off::POVRotation, r))
                cmpOff("CamCache::POV.Rotation", cc + Off::POV + Off::POVRotation,
                       cc + Off::POV + Off::POVRotation,
                       "FRotator3d pitch=" + std::to_string(r[0]) + " yaw=" + std::to_string(r[1]));
            else
                addRow("CamCache::POV.Rotation", cc + Off::POV + Off::POVRotation, -1, Z_RUIM,
                       "nao le 3 doubles — layout de rotacao divergente");
        }
        else
        {
            addRow("CamCache::POV.Location", cc + Off::POV + Off::POVLocation, -1, Z_SEM,
                   "CameraCachePrivate em 0x" + hexa(cc) + " sem FVector3d no POV");
        }
    }
    return c;
}

static void AuditActorBits(Chain& c)
{
    if (!c.pawn)
    {
        addRow("AActor::RootComponent", (long long)Off::RootComponent, -1, Z_SEM,
               "sem pawn/character no mundo atual — entrar numa partida para auditar actor+");
        return;
    }
    c.root = getPtr(c.pawn, "APawn::RootComponent", (long long)Off::RootComponent, "Component", 0xA00);
    getPtr(c.pawn, "AActor::Owner", (long long)Off::Owner, "", 0x600);
    c.mesh = getPtr(c.pawn, "APawn::Mesh", (long long)Off::Mesh, "SkeletalMeshComponent", 0xA00);
    c.ps = getPtr(c.pawn, "APawn::PlayerState", (long long)Off::PlayerState, "PlayerState", 0xA00);
    getArray(c.pawn, "AActor::ActorComponentList", 0x5B8, "Component", 2, 256, 0x900, nullptr);
    getVec3(c.root, "USceneComponent::RelativeLocation", (long long)Off::RelativeLocation, false);
    getVec3(c.root, "USceneComponent::RelativeScale3D", (long long)Off::RelativeScale3D, true);

    if (c.mesh)
    {
        getPtr(c.mesh, "USkeletalMeshComponent::SkeletalMesh", (long long)Off::SkeletalMeshAsset,
               "SkeletalMesh", 0xE00);
        int32_t n = 0;
        const uintptr_t cst = getArray(c.mesh, "Mesh::CachedComponentSpaceTransforms",
                                       (long long)Off::CachedComponentSpaceTransforms,
                                       "", 8, 400, 0x1200, &n);
        if (cst)
        {
            unsigned char t[0x60] = {};
            bool unit = false;
            if (RB(cst, t, sizeof(t)))
            {
                double q[4] = {};
                for (int i = 0; i < 4; ++i) memcpy(&q[i], t + i * 8, 8);
                const double s = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
                unit = s > 0.9 && s < 1.1;
            }
            if (!unit)
            {
                unsigned char t4[0x30] = {};
                if (RB(cst, t4, sizeof(t4)))
                {
                    float q[4] = {};
                    for (int i = 0; i < 4; ++i) memcpy(&q[i], t4 + i * 4, 4);
                    const double s = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
                    unit = s > 0.9 && s < 1.1;
                    if (unit)
                        addRow("Mesh::CST stride", -1, 0x30, Z_MOVIDO,
                               "transform em FLOAT (stride 0x30), header assume LWC 0x60");
                }
            }
            addRow("Mesh::CST quaternion unitario", -1, -1, unit ? Z_OK : Z_RUIM,
                   "bone[0] do array em " + hexa(cst) + " (num=" + std::to_string(n) + ")");
            const uintptr_t skel = getPtr(c.mesh, "USkeletalMeshComponent::Mesh->Skeleton",
                                          (long long)Off::SkeletalMeshSkeleton, "Skeleton", 0x120);
            getArray(skel, "USkeleton::BoneTree", (long long)Off::SkeletonBoneTree, "", 4, 400, 0x400, nullptr);
        }
        getVec3(c.mesh, "USkeletalMeshComponent::ComponentToWorld.Translation",
                (long long)Off::ComponentToWorldTranslation, false);
    }

    if (c.ps)
    {
        if (c.ps)
        {
            std::string t;
            if (fstringAt(c.ps, Off::PlayerNamePrivate, t))
                cmpOff("APlayerState::PlayerNamePrivate", (long long)Off::PlayerNamePrivate,
                       (long long)Off::PlayerNamePrivate, "texto=\"" + t + "\"");
            else
            {
                bool achou = false;
                for (long long o = 0x300; o < 0xD00; o += 8)
                {
                    std::string s2;
                    if (!fstringAt(c.ps, o, s2)) continue;
                    cmpOff("APlayerState::PlayerNamePrivate", (long long)Off::PlayerNamePrivate, o,
                           "texto=\"" + s2 + "\" (re-derivado)");
                    achou = true;
                    break;
                }
                if (!achou)
                    addRow("APlayerState::PlayerNamePrivate", (long long)Off::PlayerNamePrivate, -1,
                           Z_SEM, "nenhum FString legivel no PlayerState");
            }
        }
        const int team = GetScalarI32(c.ps, Off::OriginalTeamID);
        getScalar("AMarvelPlayerState::OriginalTeamID", c.ps, (long long)Off::OriginalTeamID, "team",
                  team, -1, 8, " (time do jogador)");
        getScalar("AMarvelPlayerState::bIsAlive", c.ps, (long long)Off::bIsAlive, "byte",
                  GetScalarU8(c.ps, Off::bIsAlive), 0, 1, "");
        getScalar("AMarvelPlayerState::SelectedHeroID", c.ps, (long long)Off::SelectedHeroID, "heroi",
                  GetScalarI32(c.ps, Off::SelectedHeroID), 0, 5000, " (id numerico do heroi)");
        getScalar("AMarvelPlayerState::HeroID_Controlled", c.ps, (long long)Off::HeroID_Controlled, "heroi",
                  GetScalarI32(c.ps, Off::HeroID_Controlled), 0, 5000, "");
        getScalar("AMarvelPlayerState::KillScore", c.ps, (long long)Off::KillScore, "kills",
                  GetScalarI32(c.ps, Off::KillScore), 0, 200, " — sem par de referencia, so sanidade");
        getScalar("AMarvelPlayerState::DeathScore", c.ps, (long long)Off::DeathScore, "mortes",
                  GetScalarI32(c.ps, Off::DeathScore), 0, 200, "");
        getScalar("AMarvelPlayerState::TotalDamage", c.ps, (long long)Off::TotalDamage, "dano",
                  GetScalarF32(c.ps, Off::TotalDamage), 0, 5e6, "");
    }

    AuditHealthChain(c.pawn, c.asc);
}

static void DumpRows()
{
    printf("\n%-52s %-12s %-12s %-12s %s\n", "offset", "header", "vivo", "status", "nota");
    for (const Row& r : g_rows)
        printf("%-52s %-12s %-12s %-12s %s\n", r.nome.c_str(), r.hdr.c_str(), r.got.c_str(),
               kSt[r.st], r.nota.c_str());
    int n[4] = {};
    for (const Row& r : g_rows) ++n[r.st];
    printf("\nveredito: %d OK, %d MOVIDO, %d RUIM, %d SEM-AMOSTRA (total %d)\n",
           n[Z_OK], n[Z_MOVIDO], n[Z_RUIM], n[Z_SEM], (int)g_rows.size());
}

static void WriteReport(bool allOk)
{
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string path = exe;
    const size_t s = path.find_last_of("\\/");
    path = (s == std::string::npos ? std::string() : path.substr(0, s + 1)) + "offset_audit.txt";
    FILE* f = fopen(path.c_str(), "w");
    if (!f) { printf("AVISO: nao escreveu %s\n", path.c_str()); return; }
    fprintf(f, "# auditorio de offsets na build viva  base=0x%llX  fp=0x%016llX\n",
            (unsigned long long)g_base, (unsigned long long)mrv::au::seen_fp());
    fprintf(f, "# GWorld RVA=0x%X  NamePool RVA=0x%X  (pattern scan / cache mrv::au)\n",
            (unsigned)Off::GWorld, (unsigned)Off::NamePool);
    fprintf(f, "%-52s %-12s %-12s %-12s %s\n", "offset", "header", "vivo", "status", "nota");
    for (const Row& r : g_rows)
        fprintf(f, "%-52s %-12s %-12s %-12s %s\n", r.nome.c_str(), r.hdr.c_str(), r.got.c_str(),
                kSt[r.st], r.nota.c_str());
    fclose(f);
    printf("relatorio escrito: %s\n", path.c_str());
    (void)allOk;
}

int main(int argc, char** argv)
{
    const bool loop = argc > 1 && !strcmp(argv[1], "--loop");
    if (!mrv::comm::find_driver()) { printf("driver sem responder (ADMIN? o ESP esta rodando?)\n"); return 2; }
    const DWORD pid = mrv::comm::get_process_id(mrv::comm::target_process_name);
    if (!pid) { printf("jogo nao encontrado\n"); return 2; }
    mrv::comm::process_id = (int)pid;
    g_base = mrv::comm::get_base();
    if (!g_base) { printf("base nao resolvida (pid=%u)\n", pid); return 2; }
    printf("pid=%u base=0x%llX\n\n", pid, (unsigned long long)g_base);

    const bool auOk = mrv::au::resolve(g_base);
    mrv::au::report();
    printf("globais: GWorld=0x%X NamePool=0x%X fp=0x%016llX (%s)\n",
           (unsigned)Off::GWorld, (unsigned)Off::NamePool,
           (unsigned long long)mrv::au::seen_fp(), auOk ? "validados no vivo" : "FALHARAM — usando compilados");
    if (!InitNamePool(g_base)) printf("AVISO: nomepool ilegivel — nada de classe, auditorio cego\n");

    bool clean = true;
    for (int pass = 0; ; ++pass)
    {
        g_rows.clear();
        Chain c = WalkChain();
        AuditActorBits(c);
        DumpRows();
        int nMov = 0, nRuim = 0;
        for (const Row& r : g_rows) { if (r.st == Z_MOVIDO) ++nMov; if (r.st == Z_RUIM) ++nRuim; }
        clean = (nMov == 0 && nRuim == 0);
        WriteReport(clean);
        if (!loop) break;
        Sleep(5000);
    }
    return clean ? 0 : 1;
}
