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
#include "clock.hpp"

namespace lat {

// Çağıran thread/task'ı tek bir çekirdeğe sabitle. Başarılıysa true.
inline bool pin_to_cpu(int cpu) noexcept {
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

}  // namespace lat
