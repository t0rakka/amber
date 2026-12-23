/*
    Amber HBS Archive Tool
    Copyright (C) 2026 Twilight Finland 3D Oy Ltd. All rights reserved.
*/
#define MANGO_IMPLEMENT_MAIN
#include <mango/core/system.hpp>
#include "window.hpp"

int mangoMain(const mango::CommandLine& commands)
{
    amber::runApp(commands);
    return 0;
}
