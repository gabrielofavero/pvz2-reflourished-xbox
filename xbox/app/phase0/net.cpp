/* The report channel that does not depend on files or text rendering.
 *
 * The console's file API only exposes developer packages and the Direct2D overlay
 * is dead on this SystemOS image, so the app cannot show or store its answer
 * reliably. A TCP listener can: the PC connects to <console>:27500 and reads the
 * same JSON the report file would hold.
 *
 * Needs the privateNetworkClientServer capability in the manifest.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <stdio.h>
#include <string.h>

namespace {

constexpr unsigned short kPort = 27500;

CRITICAL_SECTION g_lock;
bool g_lock_ready = false;
char g_last_report[4096] = "{\"status\":\"no report yet\"}\n";
DWORD g_report_len = 26;

DWORD WINAPI server_thread(LPVOID)
{
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        phase0_log("net: WSAStartup failed");
        return 1;
    }

    SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listener == INVALID_SOCKET) {
        phase0_log("net: socket failed %d", WSAGetLastError());
        WSACleanup();
        return 1;
    }

    BOOL reuse = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof reuse);

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(kPort);

    if (bind(listener, (sockaddr *)&addr, sizeof addr) != 0) {
        phase0_log("net: bind %u failed %d", kPort, WSAGetLastError());
        closesocket(listener);
        WSACleanup();
        return 1;
    }
    if (listen(listener, 4) != 0) {
        phase0_log("net: listen failed %d", WSAGetLastError());
        closesocket(listener);
        WSACleanup();
        return 1;
    }
    phase0_log("net: listening on %u", kPort);

    for (;;) {
        SOCKET client = accept(listener, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;

        char snapshot[4096];
        DWORD len = 0;
        if (g_lock_ready) {
            EnterCriticalSection(&g_lock);
            len = g_report_len;
            if (len >= sizeof snapshot) len = sizeof snapshot - 1;
            memcpy(snapshot, g_last_report, len);
            LeaveCriticalSection(&g_lock);
        } else {
            len = (DWORD)strlen(g_last_report);
            memcpy(snapshot, g_last_report, len);
        }

        int sent = 0;
        while ((DWORD)sent < len) {
            int n = send(client, snapshot + sent, (int)(len - sent), 0);
            if (n <= 0) break;
            sent += n;
        }
        shutdown(client, SD_SEND);
        closesocket(client);
    }
}

} /* namespace */

void phase0_net_start(void)
{
    if (!g_lock_ready) {
        InitializeCriticalSection(&g_lock);
        g_lock_ready = true;
    }
    HANDLE thread = CreateThread(nullptr, 0, server_thread, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    else phase0_log("net: CreateThread failed %lu", GetLastError());
}

void phase0_net_publish(const char *text, size_t len)
{
    if (!g_lock_ready) return;
    EnterCriticalSection(&g_lock);
    if (len >= sizeof g_last_report) len = sizeof g_last_report - 1;
    memcpy(g_last_report, text, len);
    g_last_report[len] = 0;
    g_report_len = (DWORD)len;
    LeaveCriticalSection(&g_lock);
}
