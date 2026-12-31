#include "logitech_dpi.h"
#include "hid.h"

#include <algorithm>
#include <cstdio>

namespace logitech_dpi {
namespace {

constexpr BYTE kSwId = 0x0D;

// ---- pure helpers --------------------------------------------------------

std::uint16_t CrcTable(std::uint16_t i) {
    std::uint16_t c = (std::uint16_t)(i << 8);
    for (int b = 0; b < 8; ++b) c = (c & 0x8000) ? (std::uint16_t)((c << 1) ^ 0x1021) : (std::uint16_t)(c << 1);
    return c;
}

// ---- device discovery ----------------------------------------------------

// Mirrors logitech.cpp: identifies the physical device a HID collection belongs to.
std::wstring PhysicalKey(const HidColl& c) {
    std::wstring p = c.path;
    for (auto& ch : p) ch = towlower(ch);
    size_t a = p.find(L'#');
    size_t b = a == std::wstring::npos ? a : p.find(L'#', a + 1);
    size_t e = b == std::wstring::npos ? b : p.find(L'#', b + 1);
    if (e == std::wstring::npos) return L"";
    std::wstring hw = p.substr(a + 1, b - a - 1), inst = p.substr(b + 1, e - b - 1);
    size_t col = hw.find(L"&col");
    if (col != std::wstring::npos) hw.erase(col, 6);
    size_t amp = inst.rfind(L'&');
    if (amp != std::wstring::npos) inst.erase(amp);
    return hw + L"#" + inst;
}

struct Link {
    HidDev s, l;
    bool hasS = false, hasL = false;
    USHORT pid = 0;
    BYTE idx = 0;

    bool Open(const HidColl* sc, const HidColl* lc) {
        Close();
        if (sc) hasS = s.Open(*sc);
        if (lc) hasL = l.Open(*lc);
        return hasS || hasL;
    }
    void Close() {
        if (hasS) { s.Close(); hasS = false; }
        if (hasL) { l.Close(); hasL = false; }
    }
    bool any() const { return hasS || hasL; }

    // One HID++ request; 1 reply (params in p), 0 error (code in err), -1 no answer.
    int Request(BYTE idx, BYTE b2, BYTE b3, std::initializer_list<BYTE> params, std::vector<BYTE>& p, BYTE& err,
                int timeoutMs = 1500) {
        bool useLong = hasL;
        if (!useLong && !hasS) return -1;
        std::vector<BYTE> msg(useLong ? 20 : 7, 0);
        msg[0] = useLong ? 0x11 : 0x10;
        msg[1] = idx;
        msg[2] = b2;
        msg[3] = b3;
        size_t i = 4;
        for (BYTE v : params) if (i < msg.size()) msg[i++] = v;
        l.Flush();
        s.Flush();
        if (!(useLong ? l : s).Write(msg)) return -1;
        ULONGLONG end = GetTickCount64() + timeoutMs;
        std::vector<BYTE> r;
        while ((LONGLONG)end - (LONGLONG)GetTickCount64() > 0) {
            for (HidDev* d : { &l, &s }) {
                while (d->ok() && (LONGLONG)end - (LONGLONG)GetTickCount64() > 0 && d->Read(r, 15) >= 7) {
                    if ((r[0] != 0x10 && r[0] != 0x11) || r[1] != idx) continue;
                    if (r[2] == b2 && r[3] == b3) { p.assign(r.begin() + 4, r.end()); return 1; }
                    if ((r[2] == 0xFF || r[2] == 0x8F) && r[3] == b2 && r[4] == b3) { err = r[5]; return 0; }
                }
            }
        }
        return -1;
    }

    int Call(BYTE idx, BYTE feature, BYTE fn, std::initializer_list<BYTE> params, std::vector<BYTE>& p) {
        BYTE err = 0;
        return Request(idx, feature, (BYTE)(((fn & 0x0F) << 4) | kSwId), params, p, err) == 1 ? 1 : 0;
    }

    BYTE FeatureIndex(BYTE idx, USHORT featureId) {
        std::vector<BYTE> p;
        if (Call(idx, 0x00, 0, { (BYTE)(featureId >> 8), (BYTE)featureId }, p) && !p.empty()) return p[0];
        return 0;
    }

    bool Ping(BYTE idx) {
        std::vector<BYTE> p; BYTE err = 0;
        return Request(idx, 0x00, 0x10 | kSwId, { 0, 0, 0x5A }, p, err, 1200) == 1;
    }

    std::wstring UnitId(BYTE idx) {
        BYTE f = FeatureIndex(idx, 0x0003);
        if (!f) return L"";
        std::vector<BYTE> p;
        if (!Call(idx, f, 0, {}, p) || p.size() < 5) return L"";
        if (!p[1] && !p[2] && !p[3] && !p[4]) return L"";
        return Hex4((USHORT)((p[1] << 8) | p[2])) + Hex4((USHORT)((p[3] << 8) | p[4]));
    }
};

// Opens the HID++ link behind `key` and selects the device index it names.
bool OpenByKey(const std::wstring& key, Link& link, std::wstring& error) {
    auto all = EnumHid();
    std::vector<const HidColl*> shorts, longs;
    std::vector<USHORT> pids;
    for (const auto& c : all) {
        if (c.vid != 0x046D) continue;
        if (c.page() == 0xFF00 && c.usage() == 0x0001 && c.outLen() == 7) shorts.push_back(&c);
        if (c.page() == 0xFF00 && c.usage() == 0x0002 && c.outLen() == 20) longs.push_back(&c);
        if (std::find(pids.begin(), pids.end(), c.pid) == pids.end()) pids.push_back(c.pid);
    }
    for (USHORT pid : pids) {
        std::vector<const HidColl*> s2, l2;
        for (const HidColl* c : shorts) if (c->pid == pid) s2.push_back(c);
        for (const HidColl* c : longs) if (c->pid == pid) l2.push_back(c);
        std::vector<std::wstring> groups;
        for (const auto* list : { &s2, &l2 })
            for (const HidColl* c : *list) {
                std::wstring k = PhysicalKey(*c);
                if (std::find(groups.begin(), groups.end(), k) == groups.end()) groups.push_back(k);
            }
        for (size_t g = 0; g < groups.size(); ++g) {
            std::vector<const HidColl*> gs, gl;
            for (const HidColl* c : s2) if (PhysicalKey(*c) == groups[g]) gs.push_back(c);
            for (const HidColl* c : l2) if (PhysicalKey(*c) == groups[g]) gl.push_back(c);
            if (!link.Open(gs.empty() ? nullptr : gs[0], gl.empty() ? nullptr : gl[0])) continue;
            std::wstring product = HidProduct(gl.empty() ? *gs[0] : *gl[0]);
            bool isReceiver = product.find(L"Receiver") != std::wstring::npos;
            std::wstring suffix = g ? L"#" + std::to_wstring(g + 1) : L"";
            std::vector<BYTE> indices;
            if (!isReceiver && link.Ping(0xFF)) indices = { 0xFF };
            else { indices = { 1, 2, 3, 4, 5, 6 }; }
            for (BYTE idx : indices) {
                if (!link.Ping(idx)) continue;
                std::wstring unit = link.UnitId(idx);
                std::wstring k = !unit.empty() ? L"logi:unit:" + unit
                                             : L"logi:" + Hex4(pid) + suffix + L":" + std::to_wstring(idx);
                if (k == key) { link.pid = pid; link.idx = idx; return true; }
            }
        }
    }
    link.Close();
    error = L"device not found (connect the mouse and retry)";
    return false;
}

// Locates the ONBOARD_PROFILES (0x8100) feature, its sector size and active-profile sector.
bool LocateProfile(Link& link, BYTE& feature, int& size, int& sector, std::wstring& error) {
    feature = link.FeatureIndex(link.idx, 0x8100);
    if (!feature) { error = L"device has no onboard profile (not supported)"; return false; }
    std::vector<BYTE> info;
    if (!link.Call(link.idx, feature, 0, {}, info) || info.size() < 9) { error = L"cannot read profile info"; return false; }
    size = (info[7] << 8) | info[8];
    if (size < 14 || size > 4096) { error = L"unexpected profile size"; return false; }
    std::vector<BYTE> h0;
    link.Call(link.idx, feature, 5, { 0, 0, 0, 0 }, h0);
    int base = ((h0.size() >= 4 && (h0[0] | h0[1] | h0[2] | h0[3]) == 0)) ? 1 : 0;
    std::vector<BYTE> c;
    if (!link.Call(link.idx, feature, 5, { (BYTE)base, 0, 0, 0 }, c) || c.size() < 2) {
        error = L"cannot read profile header"; return false;
    }
    sector = (c[0] << 8) | c[1];
    return true;
}

bool ReadSector(Link& link, BYTE feature, int sector, int size, std::vector<std::uint8_t>& out) {
    out.clear();
    std::vector<BYTE> c;
    int o = 0;
    while (o < size - 15) {
        if (!link.Call(link.idx, feature, 5, { (BYTE)(sector >> 8), (BYTE)(sector & 0xFF), (BYTE)(o >> 8), (BYTE)(o & 0xFF) }, c) || c.empty())
            return false;
        out.insert(out.end(), c.begin(), c.end());
        o += 16;
    }
    int lo = (size - 16) > 0 ? (size - 16) : 0;
    if (!link.Call(link.idx, feature, 5, { (BYTE)(sector >> 8), (BYTE)(sector & 0xFF), (BYTE)(lo >> 8), (BYTE)(lo & 0xFF) }, c) || c.empty())
        return false;
    int off = 16 + o - size;
    if (off < 0) off = 0;
    out.insert(out.end(), c.begin() + off, c.end());
    return (int)out.size() == size;
}

bool WriteSector(Link& link, BYTE feature, int sector, const std::vector<std::uint8_t>& bytes) {
    int len = (int)bytes.size();
    std::vector<BYTE> r;
    if (!link.Call(link.idx, feature, 6, { (BYTE)(sector >> 8), (BYTE)(sector & 0xFF), 0, 0, (BYTE)(len >> 8), (BYTE)(len & 0xFF) }, r))
        return false;
    int o = 0;
    while (o < len - 1) {
        std::vector<BYTE> chunk;
        for (int j = 0; j < 16; ++j) { int k = o + j; chunk.push_back(k < len ? bytes[k] : 0xFF); }
        if (!link.Call(link.idx, feature, 7, { chunk[0], chunk[1], chunk[2], chunk[3], chunk[4], chunk[5], chunk[6], chunk[7],
                                               chunk[8], chunk[9], chunk[10], chunk[11], chunk[12], chunk[13], chunk[14], chunk[15] }, r))
            return false;
        o += 16;
    }
    if (!link.Call(link.idx, feature, 8, {}, r)) return false;
    return true;
}

}  // namespace

std::uint16_t Crc16(const std::uint8_t* data, std::size_t len) {
    static std::uint16_t table[256];
    static bool init = false;
    if (!init) { for (int i = 0; i < 256; ++i) table[i] = CrcTable((std::uint16_t)i); init = true; }
    std::uint16_t crc = 0xFFFF;
    for (std::size_t i = 0; i < len; ++i) crc = (std::uint16_t)((crc << 8) ^ table[((crc >> 8) ^ data[i]) & 0xFF]);
    return crc;
}

bool ValidDpi(int dpi) {
    if (dpi == 0) return true;
    return dpi >= kMinDpi && dpi <= kMaxDpi && (dpi % 50) == 0;
}

bool ParseProfile(const std::vector<std::uint8_t>& sector, DpiProfile& out) {
    if (sector.size() < 14) return false;
    std::size_t n = sector.size();
    std::uint16_t calc = Crc16(sector.data(), n - 2);
    std::uint16_t stored = (std::uint16_t)((sector[n - 2] << 8) | sector[n - 1]);
    if (calc != stored) return false;
    DpiProfile p;
    p.valid = true;
    p.reportRateCode = sector[0];
    p.defaultIndex = sector[1];
    p.slotCount = kMaxSlots;
    for (int j = 0; j < kMaxSlots; ++j) p.dpi[j] = (std::uint16_t)(sector[3 + j * 2] | (sector[4 + j * 2] << 8));
    if (p.defaultIndex < 0 || p.defaultIndex >= kMaxSlots) p.defaultIndex = 0;
    out = p;
    return true;
}

bool ApplyProfile(const std::vector<std::uint8_t>& sector, const DpiProfile& profile, std::vector<std::uint8_t>& out) {
    DpiProfile current;
    if (!ParseProfile(sector, current)) return false;  // CRC must match: known layout
    if (profile.defaultIndex < 0 || profile.defaultIndex >= kMaxSlots) return false;
    for (int j = 0; j < kMaxSlots; ++j) if (!ValidDpi(profile.dpi[j])) return false;
    out = sector;
    std::size_t n = out.size();
    out[1] = (std::uint8_t)profile.defaultIndex;
    for (int j = 0; j < kMaxSlots; ++j) {
        out[3 + j * 2] = (std::uint8_t)(profile.dpi[j] & 0xFF);
        out[4 + j * 2] = (std::uint8_t)(profile.dpi[j] >> 8);
    }
    std::uint16_t crc = Crc16(out.data(), n - 2);
    out[n - 2] = (std::uint8_t)(crc >> 8);
    out[n - 1] = (std::uint8_t)(crc & 0xFF);
    return true;
}

bool IsSupportedKey(const std::wstring& key) { return key.rfind(L"logi:", 0) == 0; }

bool ReadProfile(const std::wstring& key, DpiProfile& profile, std::wstring& error) {
    Link link;
    if (!OpenByKey(key, link, error)) return false;
    BYTE feature = 0; int size = 0, sector = 0;
    if (!LocateProfile(link, feature, size, sector, error)) { link.Close(); return false; }
    std::vector<std::uint8_t> bytes;
    if (!ReadSector(link, feature, sector, size, bytes)) { link.Close(); error = L"failed to read profile"; return false; }
    link.Close();
    if (!ParseProfile(bytes, profile)) { error = L"profile data looks invalid"; return false; }
    return true;
}

bool WriteProfile(const std::wstring& key, const DpiProfile& profile, std::wstring& error) {
    Link link;
    if (!OpenByKey(key, link, error)) return false;
    BYTE feature = 0; int size = 0, sector = 0;
    if (!LocateProfile(link, feature, size, sector, error)) { link.Close(); return false; }
    std::vector<std::uint8_t> bytes;
    if (!ReadSector(link, feature, sector, size, bytes)) { link.Close(); error = L"failed to read profile"; return false; }
    std::vector<std::uint8_t> updated;
    if (!ApplyProfile(bytes, profile, updated)) { link.Close(); error = L"refusing to write: invalid DPI or profile"; return false; }
    if (!WriteSector(link, feature, sector, updated)) { link.Close(); error = L"failed to write profile"; return false; }
    Sleep(300);
    std::vector<std::uint8_t> verify;
    bool ok = ReadSector(link, feature, sector, size, verify) && verify == updated;
    link.Close();
    if (!ok) { error = L"write did not verify"; return false; }
    return true;
}

}  // namespace logitech_dpi
