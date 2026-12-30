///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   adb/AdbEntryMetadata.cpp
// Purpose:     AdbEntryMetadata implementation
// Author:      Vadim Zeitlin
// Created:     2026-12-16
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

// This is in a separate file, and not in AdbEntry.cpp, to allow using it in
// the unit tests without the dependencies of the rest of the ADB code.

#include "Mpch.h"

#ifndef  USE_PCH
#  include "Mcommon.h"
#endif //USE_PCH

#include "adb/AdbEntry.h"

#include <chrono>
#include <random>

// ============================================================================
// AdbEntryMetadata implementation
// ============================================================================

/* static */
AdbEntryMetadata AdbEntryMetadata::ForNewEntry()
{
  AdbEntryMetadata meta;
  meta.id = GenerateId();
  meta.created =
  meta.modified = Now();

  return meta;
}

namespace
{

// The time returned by AdbEntryMetadata::Now(), if overridden.
std::optional<time_t> gs_nowForTesting;

} // anonymous namespace

/* static */
time_t AdbEntryMetadata::Now()
{
  return gs_nowForTesting ? *gs_nowForTesting : time(nullptr);
}

/* static */
void AdbEntryMetadata::SetNowForTesting(std::optional<time_t> now)
{
  gs_nowForTesting = now;
}

/* static */
String AdbEntryMetadata::GenerateId()
{
  // this is only used from the main thread, so no locking is needed
  static std::mt19937_64 s_rng = []() {
    std::random_device rd;
    std::seed_seq seq{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};
    return std::mt19937_64(seq);
  }();

  using namespace std::chrono;
  const unsigned long long
    ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(),
    r1 = s_rng(),
    r2 = s_rng();

  // see RFC 9562 for the UUIDv7 layout: 48 bits of time, 4 bits of version,
  // 12 random bits, 2 bits of variant and 62 more random bits
  return String::Format("%08llx-%04llx-7%03llx-%04llx-%012llx",
                        (ms >> 16) & 0xffffffffULL,
                        ms & 0xffffULL,
                        r1 & 0xfffULL,
                        0x8000ULL | ((r1 >> 12) & 0x3fffULL),
                        r2 & 0xffffffffffffULL);
}
