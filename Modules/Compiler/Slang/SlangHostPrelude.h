#pragma once

#ifndef LYRA_MODULE_COMPILER_SLANG_HOST_PRELUDE_H
#define LYRA_MODULE_COMPILER_SLANG_HOST_PRELUDE_H

#include <Lyra/Utilities/String.h>

namespace lyra
{

    inline constexpr CString SLANG_BUILTIN_MODULE_SOURCE = R"""(
module lyra;

// a custom attribute to indicate if a constant buffer is dynamic uniform buffer
// example usage: [lyra::dynamic]
[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_dynamicAttribute { };
[__AttributeUsage(_AttributeTargets.Var)]
public struct dynamicAttribute { };

// a custom attribute to mark immediates
// example usage: [[lyra::immediates]] or [lyra::immediates]
[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_immediatesAttribute { };
[__AttributeUsage(_AttributeTargets.Var)]
public struct immediatesAttribute { };

// explicit bind group / descriptor set assignment for ParameterBlock
// example usage: [[lyra::group(0)]] or [[lyra::set(0)]]
[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_groupAttribute { public int index; };
[__AttributeUsage(_AttributeTargets.Var)]
public struct groupAttribute { public int index; };

[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_setAttribute { public int index; };
[__AttributeUsage(_AttributeTargets.Var)]
public struct setAttribute { public int index; };

// explicit binding slot assignment
// example usage: [[lyra::binding(0)]]
[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_bindingAttribute { public int index; };
[__AttributeUsage(_AttributeTargets.Var)]
public struct bindingAttribute { public int index; };

// material parameter UI range hint
// example usage: [[lyra::range(0.0, 1.0)]]
[__AttributeUsage(_AttributeTargets.Var)]
public struct lyra_rangeAttribute { public float min_val; public float max_val; };
[__AttributeUsage(_AttributeTargets.Var)]
public struct rangeAttribute { public float min_val; public float max_val; };
)""";

    // SoftGPU host-CPU workgroup barrier, LDS, and atomic intrinsics.
    // Only appended to module `lyra` when compiling for CompileTarget::HOST (LYRA_TARGET_HOST=1).
    //
    // Why each `__target_switch` has a `default:` branch even though this string is host-only:
    // Slang type- and capability-checks ALL branches of user `__target_switch` blocks (even dead
    // ones). Shaders like LightCulling.slang have `__target_switch { case cpp: ... default: ... }`
    // where SlangPreprocessor rewrites barrier/LDS/Interlocked calls inside `default:` as well.
    // Because Slang gives that `default:` branch a non-`cpp` capability, omitting `default:` here
    // would make these intrinsics `cpp`-only and fail with error[E36101]. The `default:` branches
    // exist solely for Slang's capability checker and are never emitted on `cpp` or loaded on GPU targets.
    inline constexpr CString SLANG_HOST_INTRINSICS_SOURCE = R"""(
#ifdef LYRA_TARGET_HOST
public void __lyra_group_barrier()
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_group_barrier()";
    default:
        GroupMemoryBarrierWithGroupSync();
    }
}

public uint64_t __lyra_get_lds_raw()
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "((uint64_t)__lyra_get_lds())";
    default:
        return 0;
    }
}

public void __lyra_mark_discard()
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_mark_discard()";
    default:
        discard;
    }
}

public void __lyra_clear_discard()
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_clear_discard()";
    default:
        break;
    }
}

public uint __lyra_take_discard()
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_take_discard()";
    default:
        return 0u;
    }
}

public void __lyra_interlocked_add(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_add_u32($0, $1)";
    default:
        InterlockedAdd(dest, value);
    }
}

public void __lyra_interlocked_add(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_add_u32($0, $1)";
    default:
        InterlockedAdd(dest, value, orig);
    }
}

public void __lyra_interlocked_add(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_add_i32($0, $1)";
    default:
        InterlockedAdd(dest, value);
    }
}

public void __lyra_interlocked_add(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_add_i32($0, $1)";
    default:
        InterlockedAdd(dest, value, orig);
    }
}

public void __lyra_interlocked_or(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_or_u32($0, $1)";
    default:
        InterlockedOr(dest, value);
    }
}

public void __lyra_interlocked_or(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_or_u32($0, $1)";
    default:
        InterlockedOr(dest, value, orig);
    }
}

public void __lyra_interlocked_or(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_or_i32($0, $1)";
    default:
        InterlockedOr(dest, value);
    }
}

public void __lyra_interlocked_or(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_or_i32($0, $1)";
    default:
        InterlockedOr(dest, value, orig);
    }
}

public void __lyra_interlocked_and(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_and_u32($0, $1)";
    default:
        InterlockedAnd(dest, value);
    }
}

public void __lyra_interlocked_and(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_and_u32($0, $1)";
    default:
        InterlockedAnd(dest, value, orig);
    }
}

public void __lyra_interlocked_and(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_and_i32($0, $1)";
    default:
        InterlockedAnd(dest, value);
    }
}

public void __lyra_interlocked_and(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_and_i32($0, $1)";
    default:
        InterlockedAnd(dest, value, orig);
    }
}

public void __lyra_interlocked_xor(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_xor_u32($0, $1)";
    default:
        InterlockedXor(dest, value);
    }
}

public void __lyra_interlocked_xor(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_xor_u32($0, $1)";
    default:
        InterlockedXor(dest, value, orig);
    }
}

public void __lyra_interlocked_xor(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_xor_i32($0, $1)";
    default:
        InterlockedXor(dest, value);
    }
}

public void __lyra_interlocked_xor(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_xor_i32($0, $1)";
    default:
        InterlockedXor(dest, value, orig);
    }
}

public void __lyra_interlocked_min(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_min_u32($0, $1)";
    default:
        InterlockedMin(dest, value);
    }
}

public void __lyra_interlocked_min(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_min_u32($0, $1)";
    default:
        InterlockedMin(dest, value, orig);
    }
}

public void __lyra_interlocked_min(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_min_i32($0, $1)";
    default:
        InterlockedMin(dest, value);
    }
}

public void __lyra_interlocked_min(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_min_i32($0, $1)";
    default:
        InterlockedMin(dest, value, orig);
    }
}

public void __lyra_interlocked_max(inout uint dest, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_max_u32($0, $1)";
    default:
        InterlockedMax(dest, value);
    }
}

public void __lyra_interlocked_max(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_max_u32($0, $1)";
    default:
        InterlockedMax(dest, value, orig);
    }
}

public void __lyra_interlocked_max(inout int dest, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_max_i32($0, $1)";
    default:
        InterlockedMax(dest, value);
    }
}

public void __lyra_interlocked_max(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_max_i32($0, $1)";
    default:
        InterlockedMax(dest, value, orig);
    }
}

public void __lyra_interlocked_exchange(inout uint dest, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_xchg_u32($0, $1)";
    default:
        InterlockedExchange(dest, value, orig);
    }
}

public void __lyra_interlocked_exchange(inout int dest, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$2 = __lyra_atomic_xchg_i32($0, $1)";
    default:
        InterlockedExchange(dest, value, orig);
    }
}

public void __lyra_interlocked_cmpxchg(inout uint dest, uint cmp, uint value, out uint orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$3 = __lyra_atomic_cmpxchg_u32($0, $1, $2)";
    default:
        InterlockedCompareExchange(dest, cmp, value, orig);
    }
}

public void __lyra_interlocked_cmpxchg(inout int dest, int cmp, int value, out int orig)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "*$3 = __lyra_atomic_cmpxchg_i32($0, $1, $2)";
    default:
        InterlockedCompareExchange(dest, cmp, value, orig);
    }
}

public void __lyra_interlocked_cmpstore(inout uint dest, uint cmp, uint value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_cmpxchg_u32($0, $1, $2)";
    default:
        InterlockedCompareStore(dest, cmp, value);
    }
}

public void __lyra_interlocked_cmpstore(inout int dest, int cmp, int value)
{
    __target_switch
    {
    case cpp:
        __intrinsic_asm "__lyra_atomic_cmpxchg_i32($0, $1, $2)";
    default:
        InterlockedCompareStore(dest, cmp, value);
    }
}
#endif // LYRA_TARGET_HOST
)""";

    // Appended to Slang's SLANG_SOURCE_LANGUAGE_CPP prelude for CompileTarget::HOST shared libraries.
    inline constexpr CString SLANG_HOST_CPP_PRELUDE = R"""(
// --- Lyra SoftGPU Host Runtime Prelude ---
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

struct __LyraSoftRuntime
{
    void (*group_barrier)();
    void* (*get_lds)();
};

static const __LyraSoftRuntime* __lyra_soft_rt = nullptr;

SLANG_PRELUDE_EXPORT void __lyra_bind_runtime(const __LyraSoftRuntime* rt)
{
    __lyra_soft_rt = rt;
}

static inline void __lyra_group_barrier()
{
    if (__lyra_soft_rt && __lyra_soft_rt->group_barrier)
    {
        __lyra_soft_rt->group_barrier();
    }
}

static inline void* __lyra_get_lds()
{
    return (__lyra_soft_rt && __lyra_soft_rt->get_lds) ? __lyra_soft_rt->get_lds() : nullptr;
}

static thread_local unsigned int __lyra_tls_discard = 0;

static inline void __lyra_mark_discard()
{
    __lyra_tls_discard = 1;
}

static inline void __lyra_clear_discard()
{
    __lyra_tls_discard = 0;
}

static inline unsigned int __lyra_take_discard()
{
    unsigned int v = __lyra_tls_discard;
    __lyra_tls_discard = 0;
    return v;
}

#if defined(_MSC_VER) && !defined(__clang__)
static inline unsigned int __lyra_atomic_add_u32(unsigned int* p, unsigned int v)
{
    return (unsigned int)_InterlockedExchangeAdd((volatile long*)p, (long)v);
}
static inline int __lyra_atomic_add_i32(int* p, int v)
{
    return (int)_InterlockedExchangeAdd((volatile long*)p, (long)v);
}
static inline unsigned int __lyra_atomic_or_u32(unsigned int* p, unsigned int v)
{
    return (unsigned int)_InterlockedOr((volatile long*)p, (long)v);
}
static inline int __lyra_atomic_or_i32(int* p, int v)
{
    return (int)_InterlockedOr((volatile long*)p, (long)v);
}
static inline unsigned int __lyra_atomic_and_u32(unsigned int* p, unsigned int v)
{
    return (unsigned int)_InterlockedAnd((volatile long*)p, (long)v);
}
static inline int __lyra_atomic_and_i32(int* p, int v)
{
    return (int)_InterlockedAnd((volatile long*)p, (long)v);
}
static inline unsigned int __lyra_atomic_xor_u32(unsigned int* p, unsigned int v)
{
    return (unsigned int)_InterlockedXor((volatile long*)p, (long)v);
}
static inline int __lyra_atomic_xor_i32(int* p, int v)
{
    return (int)_InterlockedXor((volatile long*)p, (long)v);
}
static inline unsigned int __lyra_atomic_xchg_u32(unsigned int* p, unsigned int v)
{
    return (unsigned int)_InterlockedExchange((volatile long*)p, (long)v);
}
static inline int __lyra_atomic_xchg_i32(int* p, int v)
{
    return (int)_InterlockedExchange((volatile long*)p, (long)v);
}
static inline unsigned int __lyra_atomic_cmpxchg_u32(unsigned int* p, unsigned int cmp, unsigned int v)
{
    return (unsigned int)_InterlockedCompareExchange((volatile long*)p, (long)v, (long)cmp);
}
static inline int __lyra_atomic_cmpxchg_i32(int* p, int cmp, int v)
{
    return (int)_InterlockedCompareExchange((volatile long*)p, (long)v, (long)cmp);
}
static inline unsigned int __lyra_atomic_min_u32(unsigned int* p, unsigned int v)
{
    unsigned int cur = *(volatile unsigned int*)p;
    for (;;)
    {
        unsigned int desired = (v < cur) ? v : cur;
        unsigned int prev = (unsigned int)_InterlockedCompareExchange((volatile long*)p, (long)desired, (long)cur);
        if (prev == cur) return prev;
        cur = prev;
    }
}
static inline int __lyra_atomic_min_i32(int* p, int v)
{
    int cur = *(volatile int*)p;
    for (;;)
    {
        int desired = (v < cur) ? v : cur;
        int prev = (int)_InterlockedCompareExchange((volatile long*)p, (long)desired, (long)cur);
        if (prev == cur) return prev;
        cur = prev;
    }
}
static inline unsigned int __lyra_atomic_max_u32(unsigned int* p, unsigned int v)
{
    unsigned int cur = *(volatile unsigned int*)p;
    for (;;)
    {
        unsigned int desired = (v > cur) ? v : cur;
        unsigned int prev = (unsigned int)_InterlockedCompareExchange((volatile long*)p, (long)desired, (long)cur);
        if (prev == cur) return prev;
        cur = prev;
    }
}
static inline int __lyra_atomic_max_i32(int* p, int v)
{
    int cur = *(volatile int*)p;
    for (;;)
    {
        int desired = (v > cur) ? v : cur;
        int prev = (int)_InterlockedCompareExchange((volatile long*)p, (long)desired, (long)cur);
        if (prev == cur) return prev;
        cur = prev;
    }
}
#else
static inline unsigned int __lyra_atomic_add_u32(unsigned int* p, unsigned int v)
{
    return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL);
}
static inline int __lyra_atomic_add_i32(int* p, int v)
{
    return __atomic_fetch_add(p, v, __ATOMIC_ACQ_REL);
}
static inline unsigned int __lyra_atomic_or_u32(unsigned int* p, unsigned int v)
{
    return __atomic_fetch_or(p, v, __ATOMIC_ACQ_REL);
}
static inline int __lyra_atomic_or_i32(int* p, int v)
{
    return __atomic_fetch_or(p, v, __ATOMIC_ACQ_REL);
}
static inline unsigned int __lyra_atomic_and_u32(unsigned int* p, unsigned int v)
{
    return __atomic_fetch_and(p, v, __ATOMIC_ACQ_REL);
}
static inline int __lyra_atomic_and_i32(int* p, int v)
{
    return __atomic_fetch_and(p, v, __ATOMIC_ACQ_REL);
}
static inline unsigned int __lyra_atomic_xor_u32(unsigned int* p, unsigned int v)
{
    return __atomic_fetch_xor(p, v, __ATOMIC_ACQ_REL);
}
static inline int __lyra_atomic_xor_i32(int* p, int v)
{
    return __atomic_fetch_xor(p, v, __ATOMIC_ACQ_REL);
}
static inline unsigned int __lyra_atomic_xchg_u32(unsigned int* p, unsigned int v)
{
    return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL);
}
static inline int __lyra_atomic_xchg_i32(int* p, int v)
{
    return __atomic_exchange_n(p, v, __ATOMIC_ACQ_REL);
}
static inline unsigned int __lyra_atomic_cmpxchg_u32(unsigned int* p, unsigned int cmp, unsigned int v)
{
    unsigned int expected = cmp;
    __atomic_compare_exchange_n(p, &expected, v, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return expected;
}
static inline int __lyra_atomic_cmpxchg_i32(int* p, int cmp, int v)
{
    int expected = cmp;
    __atomic_compare_exchange_n(p, &expected, v, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
    return expected;
}
static inline unsigned int __lyra_atomic_min_u32(unsigned int* p, unsigned int v)
{
    unsigned int cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);
    while (v < cur && !__atomic_compare_exchange_n(p, &cur, v, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
    return cur;
}
static inline int __lyra_atomic_min_i32(int* p, int v)
{
    int cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);
    while (v < cur && !__atomic_compare_exchange_n(p, &cur, v, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
    return cur;
}
static inline unsigned int __lyra_atomic_max_u32(unsigned int* p, unsigned int v)
{
    unsigned int cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);
    while (v > cur && !__atomic_compare_exchange_n(p, &cur, v, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
    return cur;
}
static inline int __lyra_atomic_max_i32(int* p, int v)
{
    int cur = __atomic_load_n(p, __ATOMIC_ACQUIRE);
    while (v > cur && !__atomic_compare_exchange_n(p, &cur, v, true, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {}
    return cur;
}
#endif
)""";

} // namespace lyra

#endif // LYRA_MODULE_COMPILER_SLANG_HOST_PRELUDE_H
