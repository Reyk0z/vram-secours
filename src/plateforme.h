/* plateforme.h - ce qui differe entre Windows (cible) et Linux (essais rapides). */
#ifndef PLATEFORME_H
#define PLATEFORME_H
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET sock_t;
#define SOCK_INVALIDE INVALID_SOCKET
#define sock_ferme closesocket
typedef HANDLE fichier_t;
typedef CRITICAL_SECTION verrou_t;
#define verrou_init(v) InitializeCriticalSection(v)
#define verrou_prend(v) EnterCriticalSection(v)
#define verrou_rend(v) LeaveCriticalSection(v)
#define THREAD_FN DWORD WINAPI
#define THREAD_FIN return 0
static int thread_lance(LPTHREAD_START_ROUTINE f, void *a) {
    HANDLE h = CreateThread(NULL, 0, f, a, 0, NULL);
    if (!h) return -1;
    CloseHandle(h);
    return 0;
}
static double maintenant_ms(void) {
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
static void dors_ms(int ms) { Sleep((DWORD)ms); }
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
typedef int sock_t;
#define SOCK_INVALIDE (-1)
#define sock_ferme close
typedef int fichier_t;
typedef pthread_mutex_t verrou_t;
#define verrou_init(v) pthread_mutex_init(v, NULL)
#define verrou_prend(v) pthread_mutex_lock(v)
#define verrou_rend(v) pthread_mutex_unlock(v)
#define THREAD_FN void *
#define THREAD_FIN return NULL
static int thread_lance(void *(*f)(void *), void *a) {
    pthread_t t;
    if (pthread_create(&t, NULL, f, a)) return -1;
    pthread_detach(t);
    return 0;
}
static double maintenant_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}
static void dors_ms(int ms) { usleep((useconds_t)ms * 1000); }
#endif
#endif
