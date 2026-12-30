///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/FakeClock.h
// Purpose:     Overriding the time used for the address book entries
// Author:      Vadim Zeitlin
// Created:     2026-12-17
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_TESTS_FAKECLOCK_H_
#define M_TESTS_FAKECLOCK_H_

#include "adb/AdbEntry.h"

// Override the time returned by AdbEntryMetadata::Now() while this object
// exists.
class FakeClock
{
public:
   explicit FakeClock(time_t now) : m_now(now) { Update(); }
   ~FakeClock() { AdbEntryMetadata::SetNowForTesting(std::nullopt); }

   FakeClock(const FakeClock&) = delete;
   FakeClock& operator=(const FakeClock&) = delete;

   time_t Now() const { return m_now; }

   void Advance(time_t seconds = 1)
   {
      m_now += seconds;
      Update();
   }

private:
   void Update() { AdbEntryMetadata::SetNowForTesting(m_now); }

   time_t m_now;
};

#endif // M_TESTS_FAKECLOCK_H_
