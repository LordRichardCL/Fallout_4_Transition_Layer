#ifndef PCH_H
#define PCH_H

// ======================================================
// Disable Boost auto-linking (prevents LNK1104 errors)
// ======================================================
#define BOOST_ALL_NO_LIB


// ======================================================
// Standard Library
// ======================================================
#include <cstdint>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>
#include <memory>
#include <utility>
#include <array>
#include <string_view>
#include <cassert>
#include <algorithm>
#include <execution>
#include <iostream>
#include <fstream>
#include <unordered_map>
#include <filesystem>
#include <mutex>
#include <atomic>

using namespace std::literals;


// ======================================================
// Windows API
// ======================================================
#include <windows.h>


// ======================================================
// F4SE Required Types (fixes UInt8/UInt16/UInt32/UInt64)
// ======================================================
#include "F4SE_Types.h"


// F4SE: only the plugin interface is used, declared in f4se_abi.hpp.
// No F4SE source tree is needed to build.
#include "f4se_abi.hpp"


// ======================================================
// External Libraries
// ======================================================
// fmt and boost were included here but never used; they slowed every
// compile and forced extra include paths. Logging is printf-style (logf).

#endif // PCH_H
