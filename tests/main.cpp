///////////////////////////////////////////////////////////////////////////////
// Project:     M - cross platform e-mail GUI client
// File name:   tests/main.cpp
// Purpose:     Entry point of the unit tests
// Author:      Vadim Zeitlin
// Created:     2026-12-10
// Copyright:   (c) 2026 Vadim Zeitlin
// Licence:     M license
///////////////////////////////////////////////////////////////////////////////

#include <catch2/catch_session.hpp>

#include <wx/init.h>

#include <clocale>
#include <cstdio>

int main(int argc, char* argv[])
{
   // Mahogany uses the locale of the user, which is normally a UTF-8 one,
   // so use it in the tests too, to allow testing case-insensitive
   // comparisons of non-ASCII characters.
   if ( !setlocale(LC_CTYPE, "C.UTF-8") )
      setlocale(LC_CTYPE, "");

   wxInitializer init;
   if ( !init.IsOk() )
   {
      fprintf(stderr, "Failed to initialize wxWidgets.\n");
      return 1;
   }

   return Catch::Session().run(argc, argv);
}
