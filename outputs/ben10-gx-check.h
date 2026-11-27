#pragma once

#include <cstdint>

struct CpuContext;

void Ben10SetAuroraLoadTlut(unsigned (*load)(unsigned, const void*, unsigned, unsigned));

struct Ben10GxCheckComplete {};
