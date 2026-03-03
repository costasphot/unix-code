// main_v2.c

#include <signal.h>
#include <string.h>
#include <unistd.h>

typedef enum ShutdownMode {
  SHUTDOWN_NONE = 0,
  SHUTDOWN_GRACEFUL,
  SHUTDOWN_FAST
} ShutdownMode;

// The prefix 'g_' is used for global variables.
static volatile sig_atomic_t g_shutdown_requested = 0;
static volatile sig_atomic_t g_shutdown_mode        = SHUTDOWN_NONE;
static volatile sig_atomic_t g_received_signal      = 0;

static void HandleSignal(int signal_number) {
  g_received_signal = signal_number;

  if (signal_number == SIGINT) {
    g_shutdown_mode      = SHUTDOWN_GRACEFUL;
    g_shutdown_requested = 1;
  } else if (signal_number == SIGTERM) {
    g_shutdown_mode      = SHUTDOWN_FAST;
    g_shutdown_requested = 1;
  }
}

// Cleanup any opened/allocated resource.
static void CleanupGraceful(void) {
  // E.g. save state, flush logs, close sockets, free memory, remove temp files etc.
}

static void CleanupFast(void) {
  // E.g. close sockets, free critical memory, minimal cleanup.
}


int main(void) {
  struct sigaction signal_action;
  memset(&signal_action, 0, sizeof(signal_action));
  signal_action.sa_handler = HandleSignal;
  sigemptyset(&signal_action.sa_mask);
  signal_action.sa_flags = 0;  // I can add e.g. SA_RESTART if needed.

  // Ctrl + C.
  if (sigaction(SIGINT,  &signal_action, NULL) != 0) {
    return 1;
  }

  // Kill default.
  if (sigaction(SIGTERM, &signal_action, NULL) != 0) {
    return 1;
  }

  // TODO
  sigset_t empty_mask;
  sigemptyset(&empty_mask);

  while (!g_shutdown_requested) {
    sigsuspend(&empty_mask);  // It sleeps until a signal arrives, without racing.
  }

  int exit_code = 0;
  
  if (g_shutdown_mode == SHUTDOWN_GRACEFUL) {
    CleanupGraceful();
    exit_code = 128 + SIGINT;  // Common convention.
  } else if (g_shutdown_mode == SHUTDOWN_FAST) {
    CleanupFast();
    exit_code = 128 + SIGTERM;
  }
  
  return exit_code;
}
