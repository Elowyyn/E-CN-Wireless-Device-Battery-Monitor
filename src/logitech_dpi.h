#pragma once
// Logitech G304 onboard-profile DPI control (HID++ 2.0 feature 0x8100 ONBOARD_PROFILES).
//
// The G304 has no easy DPI feature (0x2201); its sensitivity lives in the onboard profile
// flash. This module reads and rewrites one profile sector: byte 0 is the report-rate code,
// byte 1 selects the active DPI slot, bytes 3..12 hold five little-endian DPI values, and the
// last two bytes are a CRC-16/CCITT-FALSE (init 0xFFFF) over the rest of the sector, stored
// big-endian.
//
// The pure helpers (Crc16 / ParseProfile / ApplyProfile) are unit-testable without hardware.
// ReadProfile / WriteProfile talk to a real device by device key (logi:unit:XXXX or logi:PID:N).
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace logitech_dpi {

constexpr int kMinDpi = 200;
constexpr int kMaxDpi = 12000;
constexpr int kMaxSlots = 5;  // G304 exposes five DPI levels

struct DpiProfile {
    bool valid = false;
    int reportRateCode = 0;  // raw byte 0; left unchanged when writing
    int defaultIndex = 0;    // slot that is active (0-based)
    int slotCount = kMaxSlots;
    std::uint16_t dpi[kMaxSlots] = { 0, 0, 0, 0, 0 };  // 0 = unused slot
};

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF, no final xor.
std::uint16_t Crc16(const std::uint8_t* data, std::size_t len);

// Parses a full onboard-profile sector. Verifies the trailing CRC and that the DPI table is
// plausible. On success fills `out` and returns true.
bool ParseProfile(const std::vector<std::uint8_t>& sector, DpiProfile& out);

// Returns a copy of `sector` with the DPI table and active index replaced and the CRC recomputed.
// Fails when the sector is too short, its existing CRC is wrong (unknown layout), or a DPI value
// is out of range (see ValidDpi).
bool ApplyProfile(const std::vector<std::uint8_t>& sector, const DpiProfile& profile,
                  std::vector<std::uint8_t>& out);

// A DPI value the G304 accepts: 0 (unused slot) or a multiple of 50 in [kMinDpi, kMaxDpi].
bool ValidDpi(int dpi);

// True for a key this module can configure (any Logitech logi: key).
bool IsSupportedKey(const std::wstring& key);

// Reads the active onboard profile of the device behind `key`. `error` explains a failure.
bool ReadProfile(const std::wstring& key, DpiProfile& profile, std::wstring& error);

// Writes `profile` to the device and reads it back to verify. `error` explains a failure.
bool WriteProfile(const std::wstring& key, const DpiProfile& profile, std::wstring& error);

}  // namespace logitech_dpi
