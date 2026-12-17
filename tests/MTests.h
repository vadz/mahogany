///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/MTests.h
// Purpose:     Common header included by all the unit tests
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#ifndef M_TESTS_MTESTS_H_
#define M_TESTS_MTESTS_H_

#include "Mpch.h"
#include "Mcommon.h"

// Mcommon.h defines some macros which conflict with Catch2 ones, but we
// don't use them in the tests, so just get rid of them.
#undef CHECK
#undef FAIL

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_tostring.hpp>

// Allow Catch2 to show wxString values when the checks fail.
namespace Catch
{

template <>
struct StringMaker<wxString>
{
   static std::string convert(const wxString& s)
   {
      return '"' + s.utf8_string() + '"';
   }
};

} // namespace Catch

#endif // M_TESTS_MTESTS_H_
