// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
namespace hbboot::adapters {
enum class Result : uint8_t { absent, invalid, headers_ok, abi_pending, available, verified_abi_pending };
enum class Media : uint8_t { disabled, no_catalog, rejected, catalog };
struct Inspection {
    Media media{};
    Result targets[4]{};
};
using Read=bool (*)(void* context,uint32_t lba,uint8_t (&sector)[512]);
// One bounded catalog sector plus at most five payload header sectors.
// Only an inspection result is returned; no executable loading or jumping.
Inspection inspect(Read read,void* context,uint32_t sectors);
bool native_header(const uint8_t* image,uint32_t bytes);
bool ntatv_header(const uint8_t* image,uint32_t bytes);
struct NTLayout { uint32_t offset, file_bytes, address, memory_bytes, entry; };
// NTATV 1.1 mapped PE envelope, distinct from the HBU flat Mach-O.
bool ntatv_layout(const uint8_t* image,uint32_t bytes,NTLayout& out);
uint32_t crc32(const uint8_t* data,unsigned bytes);
}
