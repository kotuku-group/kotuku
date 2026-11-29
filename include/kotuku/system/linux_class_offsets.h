#pragma once

//  linux_class_offsets.h
//
//  Platform-specific origins for generated direct class-field access.  These values describe the 64-bit Linux
//  GCC/libstdc++ ABI and are maintained in module sections by the IDL header generator.

#include <cstdint>

inline constexpr int32_t CLASS_OFFSET = 96;

// Audio module start
// Audio module end

// Display module start
// Display module end

// Filters module start
inline constexpr int32_t CLASS_OFFSET_FILTEREFFECT = 256;
// Filters module end

// Image module start
// Image module end

// Network module start
inline constexpr int32_t CLASS_OFFSET_NETSOCKET = 384;
// Network module end

// Processes module start
// Processes module end

// Scintilla module start
// Scintilla module end

// Script module start
// Script module end

// Vector module start
inline constexpr int32_t CLASS_OFFSET_GRADIENT = 296;
inline constexpr int32_t CLASS_OFFSET_VECTOR = 952;
// Vector module end
