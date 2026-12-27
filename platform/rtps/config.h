/*
The MIT License
Copyright (c) 2019 Lehrstuhl Informatik 11 - RWTH Aachen University
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE

This file is part of embeddedRTPS.

Author: i11 - Embedded Software, RWTH Aachen University
*/

#ifndef RTPS_CONFIG_H
#define RTPS_CONFIG_H

#include "rtps/common/types.h"

#ifdef ESP_PLATFORM
#include "freertos/FreeRTOS.h"
#endif

#ifndef MROS2_RTPS_HISTORY_CAPACITY
#define MROS2_RTPS_HISTORY_CAPACITY 10
#endif

#ifndef MROS2_RTPS_STATELESS_HISTORY_CAPACITY
#define MROS2_RTPS_STATELESS_HISTORY_CAPACITY MROS2_RTPS_HISTORY_CAPACITY
#endif

#ifndef MROS2_RTPS_HEARTBEAT_PERIOD_MS
#define MROS2_RTPS_HEARTBEAT_PERIOD_MS 4000
#endif

// Bytes for the DDS name of a message type, with the terminating NUL. The
// longest one found in common ROS 2 packages, Autoware included, needs 73.
// For a longer one, set it in the
// CMakeLists.txt of the app, between include(...project.cmake) and project():
//   idf_build_set_property(COMPILE_DEFINITIONS "MROS2_MAX_TYPENAME_LENGTH=100" APPEND)
#ifndef MROS2_MAX_TYPENAME_LENGTH
#define MROS2_MAX_TYPENAME_LENGTH 80
#endif

#ifndef MROS2_QOS_MONITOR_PERIOD_MS
#define MROS2_QOS_MONITOR_PERIOD_MS 10
#endif

#ifndef MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK
#define MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK 0
#endif

#if MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK != 0 && \
    MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK != 1
#error "MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK must be 0 or 1"
#endif

namespace rtps
{

#define IS_LITTLE_ENDIAN 1

// define only if using FreeRTOS
#define OS_IS_FREERTOS

namespace Config
{
const VendorId_t VENDOR_ID = {13, 37};
/* setting IP address for RTPS was moved to mros2-<pf>/target/mros2_target.cpp */
//const std::array<uint8_t, 4> IP_ADDRESS = {
//    192, 168, 11, 107
//}; // Needs to be set in lwipcfg.h too.
extern std::array<uint8_t, 4> IP_ADDRESS;
const GuidPrefix_t BASE_GUID_PREFIX{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12};

const uint8_t DOMAIN_ID = 0; // 230 possible with UDP
const uint8_t NUM_STATELESS_WRITERS = 4;
const uint8_t NUM_STATELESS_READERS = 4;
// Static-peer discovery (embeddedRTPS: rtps/discovery/StaticPeerDiscovery.h)
// reaches one configured ROS 2 host by unicast, for networks that drop UDP
// multicast. It is on only when platform/rtps/config_local.h exists and names
// that host, as REMOTE_PARTICIPANT_IP; without the file this is a plain
// multicast deployment and no packet goes to a fixed address.
// The file holds one line, for example
//   const std::array<uint8_t, 4> REMOTE_PARTICIPANT_IP{192, 168, 1, 20};
#if defined(__has_include)
#if __has_include("config_local.h")
#include "config_local.h"
#ifndef RTPS_STATIC_PEER_DISCOVERY
#define RTPS_STATIC_PEER_DISCOVERY 1
#endif
#endif
#endif
#ifndef RTPS_STATIC_PEER_DISCOVERY
#define RTPS_STATIC_PEER_DISCOVERY 0
// Unused without static-peer discovery.
const std::array<uint8_t, 4> REMOTE_PARTICIPANT_IP{192, 168, 0, 2};
#endif
// Ports of the configured remote participant, for domain 0 and its first
// participant (participantId 0), as DDSI-RTPS 9.6.1.1 assigns them with the
// default PB 7400, DG 250, PG 2, d0 0, d1 10, d3 11:
//   SPDP (metatraffic multicast) 7400 = PB + DG * domain + d0
//   SEDP (metatraffic unicast)   7410 = PB + DG * domain + d1 + PG * id
//   user data (unicast)          7411 = PB + DG * domain + d3 + PG * id
// Fast DDS binds 7400 on all addresses with address reuse, so it also takes
// the unicast SPDP announcement the board sends when the network drops
// multicast. With several host processes on the same port, Linux hands a
// unicast datagram to only one of them; participants other than the first
// are then discovered only through their own announcements.
const uint16_t REMOTE_SPDP_PORT = 7400;
const uint16_t REMOTE_SEDP_PORT = 7410;
const uint16_t REMOTE_USER_DATA_PORT = 7411;

const uint8_t NUM_STATEFUL_READERS = 9; // 3 built-in + 6 user
const uint8_t NUM_STATEFUL_WRITERS = 9; // 3 built-in + 6 user
const uint8_t MAX_NUM_PARTICIPANTS = 1;
const uint8_t NUM_WRITERS_PER_PARTICIPANT = 16;
const uint8_t NUM_READERS_PER_PARTICIPANT = 16;
// Also the built-in SEDP endpoints' limit: they need one proxy per remote
// participant (see the static_assert after SPDP_MAX_NUMBER_FOUND_PARTICIPANTS).
const uint8_t NUM_WRITER_PROXIES_PER_READER = 10;
const uint8_t NUM_READER_PROXIES_PER_WRITER = 10;

const uint8_t MAX_NUM_UNMATCHED_REMOTE_WRITERS = 15;
const uint8_t MAX_NUM_UNMATCHED_REMOTE_READERS = 15;

const uint8_t MAX_NUM_READER_CALLBACKS = 5;

static_assert(MROS2_RTPS_STATELESS_HISTORY_CAPACITY > 0 &&
                  MROS2_RTPS_STATELESS_HISTORY_CAPACITY <= 255,
              "MROS2_RTPS_STATELESS_HISTORY_CAPACITY must fit uint8_t");
const uint8_t HISTORY_SIZE_STATELESS =
    static_cast<uint8_t>(MROS2_RTPS_STATELESS_HISTORY_CAPACITY);
static_assert(MROS2_RTPS_HISTORY_CAPACITY > 0 &&
                  MROS2_RTPS_HISTORY_CAPACITY <= 255,
              "MROS2_RTPS_HISTORY_CAPACITY must fit uint8_t");
const uint8_t HISTORY_SIZE_STATEFUL =
    static_cast<uint8_t>(MROS2_RTPS_HISTORY_CAPACITY);

static_assert(MROS2_MAX_TYPENAME_LENGTH > 0 && MROS2_MAX_TYPENAME_LENGTH <= 255,
              "MROS2_MAX_TYPENAME_LENGTH must fit uint8_t");
const uint8_t MAX_TYPENAME_LENGTH =
    static_cast<uint8_t>(MROS2_MAX_TYPENAME_LENGTH);
const uint8_t MAX_TOPICNAME_LENGTH = 40;

const int HEARTBEAT_STACKSIZE = 4096;          // byte
const int THREAD_POOL_WRITER_STACKSIZE = 4096; // byte
const int THREAD_POOL_READER_STACKSIZE = 4096; // byte
const uint16_t SPDP_WRITER_STACKSIZE = 4096;   // byte

static_assert(MROS2_RTPS_HEARTBEAT_PERIOD_MS > 0 &&
                  MROS2_RTPS_HEARTBEAT_PERIOD_MS <= 65535,
              "MROS2_RTPS_HEARTBEAT_PERIOD_MS must fit uint16_t");
const uint16_t SF_WRITER_HB_PERIOD_MS =
    static_cast<uint16_t>(MROS2_RTPS_HEARTBEAT_PERIOD_MS);
static_assert(MROS2_QOS_MONITOR_PERIOD_MS > 0 &&
                  MROS2_QOS_MONITOR_PERIOD_MS <= 1000,
              "MROS2_QOS_MONITOR_PERIOD_MS must fit the supported range");
const uint16_t QOS_MONITOR_PERIOD_MS =
    static_cast<uint16_t>(MROS2_QOS_MONITOR_PERIOD_MS);
#ifdef ESP_PLATFORM
const uint16_t QOS_MONITOR_EFFECTIVE_PERIOD_MS = static_cast<uint16_t>(
    ((MROS2_QOS_MONITOR_PERIOD_MS + portTICK_PERIOD_MS - 1) /
     portTICK_PERIOD_MS) *
    portTICK_PERIOD_MS);
static_assert(QOS_MONITOR_EFFECTIVE_PERIOD_MS >= QOS_MONITOR_PERIOD_MS,
              "QoS monitor period must not be shortened by tick conversion");
static_assert(QOS_MONITOR_EFFECTIVE_PERIOD_MS % portTICK_PERIOD_MS == 0,
              "QoS monitor period must align to a scheduler tick");
#endif
const uint16_t SPDP_RESEND_PERIOD_MS = 1000;
const uint8_t SPDP_CYCLECOUNT_HEARTBEAT =
    2; // skip x SPDP rounds before checking liveliness
const uint8_t SPDP_WRITER_PRIO = 24;
// Every ROS 2 process is a participant: each node, each ros2 CLI command and
// the ros2 daemon. With 5, the board stopped matching a host publisher once two
// unrelated nodes shared its domain.
const uint8_t SPDP_MAX_NUMBER_FOUND_PARTICIPANTS = 10;
const uint8_t SPDP_MAX_NUM_LOCATORS = 5;
// The built-in SEDP Readers and Writers hold one proxy per remote participant.
// With fewer proxies than participants, a participant beyond them is kept but
// its endpoints are never received, and nothing reports it.
static_assert(NUM_WRITER_PROXIES_PER_READER >=
                      SPDP_MAX_NUMBER_FOUND_PARTICIPANTS &&
                  NUM_READER_PROXIES_PER_WRITER >=
                      SPDP_MAX_NUMBER_FOUND_PARTICIPANTS,
              "built-in SEDP endpoints need a proxy for every remote "
              "participant SPDP keeps");
const Duration_t SPDP_DEFAULT_REMOTE_LEASE_DURATION = {
    12, 0
}; // Doubles as (a) the lease duration THIS node announces in its SPDP
// DATA(p) (see SPDPAgent) and (b) the fallback for remotes that omit one.
// Keep it short-but-safe: 12 s = 12 announcements at SPDP_RESEND_PERIOD_MS
// = 1000, so peers drop a rebooted node's ghost within ~12 s instead of
// holding stale reliable-stream state for 100 s.
const Duration_t SPDP_MAX_REMOTE_LEASE_DURATION = {
    180,
    0
}; // Absolute maximum lease duration, ignoring remote participant info

const Duration_t SPDP_LEASE_DURATION = {100, 0};

const int MAX_NUM_UDP_CONNECTIONS = 10;

const int THREAD_POOL_NUM_WRITERS = 1;
const int THREAD_POOL_NUM_READERS = 1;
const int THREAD_POOL_WRITER_PRIO = 24;
const int THREAD_POOL_READER_PRIO = 24;
const int THREAD_POOL_WORKLOAD_QUEUE_LENGTH = 20;
// ThreadSafeCircularBuffer exposes exactly its SIZE template capacity (it
// owns one additional sentinel slot internally). Reserve one coalesced retry
// for every local Writer, with no unexplained spare application slot.
const int THREAD_POOL_RETRY_QUEUE_LENGTH =
    NUM_STATEFUL_WRITERS + NUM_STATELESS_WRITERS;
static_assert(
    THREAD_POOL_RETRY_QUEUE_LENGTH ==
        NUM_STATEFUL_WRITERS + NUM_STATELESS_WRITERS,
    "retry queue must hold one claim for every configured Writer");
// DATA with ENTITYID_UNKNOWN does not carry a topic name. Keep speculative
// no-SEDP routing disabled by default; enable only for a controlled legacy
// setup with exactly one user Reader.
constexpr bool ALLOW_UNMATCHED_USER_READER_FALLBACK =
    MROS2_ALLOW_UNMATCHED_USER_READER_FALLBACK == 1;

constexpr int OVERALL_HEAP_SIZE =
    THREAD_POOL_NUM_WRITERS * THREAD_POOL_WRITER_STACKSIZE +
    THREAD_POOL_NUM_READERS * THREAD_POOL_READER_STACKSIZE +
    MAX_NUM_PARTICIPANTS * SPDP_WRITER_STACKSIZE +
    NUM_STATEFUL_WRITERS * HEARTBEAT_STACKSIZE;
} // namespace Config
} // namespace rtps

#endif // RTPS_CONFIG_H
