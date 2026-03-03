// main_v1.c

#include <signal.h>
#include <string.h>
#include <unistd.h>

// Global flags.
static volatile sig_atomic_t g_got_sigint = 0;
static volatile sig_atomic_t g_got_sigterm = 0;

static void HandleSignal(int signal_number) {
  if (signal_number == SIGINT)  { g_got_sigint = 1; }
  if (signal_number == SIGTERM) { g_got_sigterm = 1; }
}

int main(void) {
  struct sigaction signal_action;
  memset(&signal_action, 0, sizeof(signal_action));
  signal_action.sa_handler = HandleSignal;
  sigemptyset(&signal_action.sa_mask);

  sigaction(SIGINT,  &signal_action, NULL);   // Ctrl + C.
  sigaction(SIGTERM, &signal_action, NULL);   // Kill default.

  while (1) {
    if (g_got_sigint) {
      // Graceful cleanup.
      break;
    }
    
    if (g_got_sigterm) {
      // Cleanup / exit.
      break;
    }
    
    pause();  // Waits until a signal arrives.
  }

  return 0;
}
