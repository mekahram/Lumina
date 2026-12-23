// lat/cpu.hpp — Adım 5: thread'i bir çekirdeğe sabitleme (pinning) ve
// "şu an hangi çekirdekteyim?" sorusu.
//
// Neden pinning? İşletim sistemi thread'ini istediği an başka çekirdeğe
// taşıyabilir. Taşınınca:
//   - L1/L2 cache soğuk kalır (veri yeniden yüklenir -> mikrosaniyeler),
//   - eski TSC'lerde iki çekirdeğin sayacı farklı olabilir,
//   - ölçümün ortasında taşınırsan sonuç çöp olur.
// HFT'de kritik thread'ler bir çekirdeğe sabitlenir; o çekirdek ideal olarak
// işletim sisteminden de izole edilir (isolcpus, nohz_full — ileride).
//
// Platform farkı:
//   Windows : işlemci grubu ve grup içi mantıksal CPU numarası.
//   Linux   : pthread_setaffinity_np ile gerçek sabitleme.
//   VxWorks : SMP çekirdekte taskCpuAffinitySet (RTP+DKM) ve vxCpuIndexGet (DKM).
//   macOS   : sabitleme API'si YOK. Sadece "affinity tag" ipucu var ve Apple
//             Silicon'da o da yok sayılır. Ayrıca P (performans) ve E (verimlilik)
//             çekirdekleri var: QoS ile "beni P çekirdeğinde tut" denebilir.
//   diğer   : desteklenmiyor, false döner.
#pragma once

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#define LAT_UNDEF_NOMINMAX
#endif
#include <windows.h>
#ifdef LAT_UNDEF_NOMINMAX
#undef NOMINMAX
#undef LAT_UNDEF_NOMINMAX
#endif
#elif defined(__linux__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <pthread.h>
#include <sched.h>
#elif defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#elif defined(__VXWORKS__) || defined(__vxworks)
#include <vxWorks.h>
#include <taskLib.h>
#if defined(_WRS_CONFIG_SMP) && __has_include(<cpuset.h>)
#include <cpuset.h>
#define LAT_VXWORKS_HAS_CPUSET 1
#endif
#if defined(_WRS_KERNEL) && defined(LAT_VXWORKS_HAS_CPUSET) && __has_include(<vxCpuLib.h>)
#include <vxCpuLib.h>
#define LAT_VXWORKS_HAS_CPU_INDEX 1
#endif
#endif

#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "clock.hpp"

namespace lat {

namespace detail {
struct ThreadAffinity {
    bool initialized = false;
    int cpu = -1;
};
inline thread_local ThreadAffinity affinity_state;

inline bool set_thread_affinity(int cpu) noexcept {
    if (cpu < 0) return false;
#if defined(_WIN32)
    // Keep group numbers stable even when a group has fewer than 64 CPUs.
    const auto group = static_cast<unsigned>(cpu) / 64;
    const auto index = static_cast<unsigned>(cpu) % 64;
    if (group >= GetActiveProcessorGroupCount() || index >= sizeof(KAFFINITY) * CHAR_BIT)
        return false;
    GROUP_AFFINITY affinity{};
    affinity.Group = static_cast<WORD>(group);
    affinity.Mask = KAFFINITY{1} << index;
    return SetThreadGroupAffinity(GetCurrentThread(), &affinity, nullptr) != 0;
#elif defined(__linux__)
    if (cpu >= CPU_SETSIZE) return false;
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(cpu, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#elif defined(LAT_VXWORKS_HAS_CPUSET)
    // CPUSET_SET itself does not validate the shift count.
    if (static_cast<unsigned>(cpu) >= sizeof(cpuset_t) * CHAR_BIT) return false;
    cpuset_t set;
    CPUSET_ZERO(set);
    CPUSET_SET(set, static_cast<unsigned int>(cpu));
    return taskCpuAffinitySet(taskIdSelf(), set) == OK;
#else
    return false;
#endif
}

}  // namespace detail

// Explicit pinning wins over LAT_PIN_CPU, including for nested measurement modes.
inline bool pin_to_cpu(int cpu) noexcept {
    if (!detail::set_thread_affinity(cpu)) return false;
    detail::affinity_state = {true, cpu};
    return true;
}

// macOS'ta en iyi yapabileceğimiz: thread'i "kullanıcı etkileşimli" QoS
// sınıfına almak. Zamanlayıcı bunu P çekirdeklerinde tutmayı tercih eder.
inline bool prefer_performance_cores() noexcept {
#if defined(__APPLE__)
    return pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
#else
    return false;
#endif
}

// Şu an hangi çekirdekteyiz? Bilinmiyorsa -1.
// x86'da rdtscp'nin aux değerini kullanıyoruz: Linux oraya
// (numa_node << 12) | cpu yazar. Ucuz (bir rdtscp) ve sistem çağrısı yok.
inline int current_cpu() noexcept {
#if defined(_WIN32)
    PROCESSOR_NUMBER number{};
    GetCurrentProcessorNumberEx(&number);
    return 64 * static_cast<int>(number.Group) + number.Number;
#elif defined(LAT_CLOCK_X86) && defined(__linux__)
    unsigned aux;
    Clock::stop(aux);
    return static_cast<int>(aux & 0xFFF);
#elif defined(__linux__)
    return sched_getcpu();
#elif defined(LAT_VXWORKS_HAS_CPU_INDEX)
    return static_cast<int>(vxCpuIndexGet());
#else
    return -1;
#endif
}

// Apply the environment policy once per measuring thread. An explicit CPU
// can also be requested before calibration or when configuring a new Bench.
inline int prepare_measurement_thread(int cpu = -1) noexcept {
    if (cpu == -1) {
        if (detail::affinity_state.initialized) return detail::affinity_state.cpu;
        detail::affinity_state.initialized = true;
        const char* setting = std::getenv("LAT_PIN_CPU");
        if (!setting || !*setting) return -1;
        if (std::strcmp(setting, "current") == 0) {
            cpu = current_cpu();
            if (cpu < 0) {
                std::fprintf(
                    stderr,
                    "lat: LAT_PIN_CPU=current requires a readable CPU ID, affinity unchanged\n");
                return -1;
            }
        } else {
            cpu = 0;
            for (const char* p = setting; *p; ++p) {
                const int digit = *p - '0';
                if (digit < 0 || digit > 9 || cpu > (INT_MAX - digit) / 10) {
                    std::fprintf(stderr, "lat: LAT_PIN_CPU must be a nonnegative integer or "
                                         "current, affinity unchanged\n");
                    return -1;
                }
                cpu = cpu * 10 + digit;
            }
        }
    }
    if (pin_to_cpu(cpu)) return cpu;
    std::fprintf(stderr,
                 "lat: could not pin this thread to CPU %d, continuing with existing affinity\n",
                 cpu);
    return -1;
}

}  // namespace lat
