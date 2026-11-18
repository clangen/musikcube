include(CheckCXXSourceCompiles)

INCLUDE(CheckCXXSourceCompiles)
INCLUDE(CheckLibraryExists)

# Sometimes linking against libatomic is required for atomic ops, if
# the platform doesn't support lock-free atomics.

function(check_working_cxx_atomics varname)
  CHECK_CXX_SOURCE_COMPILES("
#include <atomic>
std::atomic<int> x;
int main() {
  _Atomic(u128) v = { {0,0} };
  u128 tmp;

  // These map to __atomic_load/__atomic_store/__atomic_exchange for 16 bytes
  __atomic_load(&v, &tmp, __ATOMIC_SEQ_CST);
  __atomic_store(&v, &tmp, __ATOMIC_SEQ_CST);
  __atomic_exchange(&v, &tmp, &tmp, __ATOMIC_SEQ_CST);

  // Also hit a fetch-add on 8 bytes for good measure
  _Atomic(unsigned long long) x = 0;
  __atomic_fetch_add(&x, 1ULL, __ATOMIC_SEQ_CST);
  return (int)(x + tmp.a + tmp.b);
}
" ${varname})
endfunction(check_working_cxx_atomics)

function(check_working_cxx_atomics64 varname)
  CHECK_CXX_SOURCE_COMPILES("
#include <atomic>
#include <cstdint>
std::atomic<uint64_t> x (0);
int main() {
  uint64_t i = x.load(std::memory_order_relaxed);
  return 0;
}
" ${varname})
endfunction(check_working_cxx_atomics64)


# This isn't necessary on MSVC, so avoid command-line switch annoyance
# by only running on GCC-like hosts.
if (LLVM_COMPILER_IS_GCC_COMPATIBLE)
  # First check if atomics work without the library.
  check_working_cxx_atomics(HAVE_CXX_ATOMICS_WITHOUT_LIB)
  # If not, check if the library exists, and atomics work with it.
  if(NOT HAVE_CXX_ATOMICS_WITHOUT_LIB)
    check_library_exists(atomic __atomic_fetch_add_4 "" HAVE_LIBATOMIC)
    if( HAVE_LIBATOMIC )
      list(APPEND CMAKE_REQUIRED_LIBRARIES "atomic")
      check_working_cxx_atomics(HAVE_CXX_ATOMICS_WITH_LIB)
      if (NOT HAVE_CXX_ATOMICS_WITH_LIB)
	message(FATAL_ERROR "Host compiler must support std::atomic!")
      endif()
    else()
      set(${out_var} ${${out_var}} atomic PARENT_SCOPE)
      message(STATUS "[check-atomic] added libatomic")
    endif()
  endif()
endfunction()
