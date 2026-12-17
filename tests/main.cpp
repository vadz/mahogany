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

#include <cstdio>

int main(int argc, char* argv[])
{
   wxInitializer init;
   if ( !init.IsOk() )
   {
      fprintf(stderr, "Failed to initialize wxWidgets.\n");
      return 1;
   }

   return Catch::Session().run(argc, argv);
}
