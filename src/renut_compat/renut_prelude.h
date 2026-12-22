// Included before every Renut file: what the older rexglue's headers brought in for free.
#pragma once
#include <fmt/format.h>
#include <rex/types.h>
#include <rex/memory/mapped_ptr.h>
namespace rex {
using ::rex::memory::MappedPtr;
}
using mapped_u32 = rex::memory::MappedPtr<rex::be_u32>;
using mapped_void = rex::memory::MappedPtr<void>;
