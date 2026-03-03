// main.c

// Compile (Linux):
// gcc -std=c11 -Wall -Wextra -O2 -g -o pg_kill pg_kill.c

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/*
  Glossary:
  - PID: Process ID
  - PGID: Process Group ID
  - setpgid(pid, pgid): βάζει τη διεργασία pid στο group pgid
  - kill(-pgid, signal): στέλνει signal σε ΟΛΟ το process group (PGID = pgid)

  Σημείωση για signal handlers:
  - Μέσα στον handler: ΜΟΝΟ "flag setting" ('volatile sig_atomic_t').
  - Όχι printf/malloc/free/κλπ (δεν είναι async-signal-safe).
*/

static volatile sig_atomic_t g_shutdown_requested = 0;
static volatile sig_atomic_t g_shutdown_signal    = 0;

static void TerminationHandler(int signal_number) {
  g_shutdown_signal = signal_number;
  g_shutdown_requested = 1;
}

static int InstallTerminationHandlers(void) {
  struct sigaction action;
  memset(&action, 0, sizeof(action));

  action.sa_handler = TerminationHandler;
  sigemptyset(&action.sa_mask);
  action.sa_flags = 0;

  if (sigaction(SIGTERM, &action, NULL) != 0) {
    return -1;
  }
  if (sigaction(SIGINT, &action, NULL) != 0) {  // Ctrl + C.
    return -1;
  }

  return 0;
}

static void ChildCleanupGraceful(const char* child_name) {
  // Κλείσιμο αρχείων, sockets, flush logs, free resources κλπ (graceful cleanup).
  (void)child_name;
}

static void ChildCleanupFast(const char* child_name) {
  // Minimal/fast cleanup (π.χ. κλείνουμε μόνο τα κρίσιμα).
  (void)child_name;
}

static void ChildWorkLoop(const char* child_name) {
  const pid_t my_pid = getpid();
  const pid_t my_pgid = getpgrp();

  printf("[%s] PID=%ld, PGID=%ld: started\n",
      child_name, (long)my_pid, (long)my_pgid);

  while (!g_shutdown_requested) {
    printf("[%s] PID=%ld still running...\n",
        child_name, (long)my_pid);
    sleep(1);  // Αν διακοπεί από signal, ξαναμπαίνουμε loop και βλέπουμε flag.
  }

  if (g_shutdown_signal == SIGINT) {
    printf("[%s] PID=%ld: got SIGINT -> graceful shutdown\n",
        child_name, (long)my_pid);
    ChildCleanupGraceful(child_name);
  } else if (g_shutdown_signal == SIGTERM) {
    printf("[%s] PID=%ld: got SIGTERM -> fast shutdown\n",
        child_name, (long)my_pid);
    ChildCleanupFast(child_name);
  } else {
    printf("[%s] PID=%ld: got signal %d -> shutdown\n",
        child_name, (long)my_pid, (int)g_shutdown_signal);
    ChildCleanupGraceful(child_name);
  }

  printf("[%s] PID=%ld: exiting cleanly.\n",
      child_name, (long)my_pid);
}

static int WaitForChild(pid_t child_pid, int* out_status) {
  while (1) {
    const pid_t waited = waitpid(child_pid, out_status, 0);
    if (waited >= 0) {
      return 0;
    }

    if (errno == EINTR) {
      continue;  // Αν διακοπεί από signal, ξαναπροσπαθούμε.
    }

    return -1;
  }
}

static void SendSignalToProcessGroup(pid_t pgid, int signal_number) {
  // 'kill(-pgid, sig)': "-pgid" => process group, όχι μεμονωμένη διεργασία.
  if (kill(-pgid, signal_number) != 0) {
    perror("kill(-pgid, sig) failed");
  }
}

/*
  'exit()' vs '_exit()' (πολύ σημαντικό μετά από fork):

  - 'exit(status)':
    * Τερματισμός μέσω libc (user-space).
    * Κάνει flush/close τα stdio streams (π.χ. stdout), τρέχει 'atexit()' handlers,
        και γενικά εκτελεί "cleanup" της C βιβλιοθήκης.

  - '_exit(status)':
    * Άμεσος τερματισμός μέσω kernel (system call).
    * ΔΕΝ τρέχει 'atexit()' handlers και ΔΕΝ κάνει flush τα stdio buffers.

  Γιατί προτιμάμε '_exit()' στο child μετά από 'fork()';
  - Το παιδί κληρονομεί αντίγραφο των stdio buffers του γονέα. Αν καλέσει 'exit()',
      μπορεί να γίνει διπλό flush (μία φορά από το child, μία φορά από τον parent),
      άρα διπλοεμφάνιση output ή ανεπιθύμητες παρενέργειες (και διπλή εκτέλεση 'atexit()').
  - Με '_exit()' αποφεύγουμε αυτά τα “libc side-effects” και τερματίζουμε καθαρά.

  (Στον parent, συνήθως χρησιμοποιούμε 'exit()'/return από main για κανονικό cleanup.)
*/


int main(void) {
  enum { CHILD_COUNT = 2 };  // Compile-time constant.

  const unsigned int PARENT_WAIT_SECONDS = 3;
  const int          SIGNAL_TO_SEND      = SIGTERM;

  pid_t child_pids[CHILD_COUNT];
  pid_t children_pgid = -1;

  // Κάνουμε τα stdout line-buffered για να μη "κολλάνε" τα prints όταν τρέχουμε από terminal.
  setvbuf(stdout, NULL, _IOLBF, 0);

  // 1) Fork πρώτου παιδιού: θα γίνει process group leader (PGID = PID του).
  const pid_t first_child_pid = fork();
  if (first_child_pid < 0) {
    perror("fork (first child) failed");
    return 1;
  }

  if (first_child_pid == 0) {
    // --- First child ---
    if (setpgid(0, 0) != 0) {  // (0, 0) => "βάλε εμένα σε νέο group με leader εμένα"
      perror("setpgid (first child) failed");
      _exit(1);
    }

    if (InstallTerminationHandlers() != 0) {
      perror("install signal handlers failed in first child");
      _exit(1);
    }

    ChildWorkLoop("child-1");
    _exit(0);
  }

  // --- Parent ---
  child_pids[0] = first_child_pid;
  children_pgid = first_child_pid;  // Στόχος: PGID == PID του 1ου παιδιού.

  // Optional anti-race: Ο γονέας επίσης προσπαθεί να το βάλει στο group.
  // Αν το παιδί το έκανε ήδη, το setpgid συνήθως είναι OK (ή αποτυγχάνει gracefully).
  (void)setpgid(first_child_pid, children_pgid);

  // 2) Fork δεύτερου παιδιού: μπαίνει στο ίδιο process group.
  const pid_t second_child_pid = fork();
  if (second_child_pid < 0) {
    perror("fork (second child) failed");
    return 1;
  }

  if (second_child_pid == 0) {
    // --- Second child ---
    if (setpgid(0, children_pgid) != 0) {
      perror("setpgid (second child) failed");
      _exit(1);
    }

    if (InstallTerminationHandlers() != 0) {
      perror("install signal handlers failed in second child");
      _exit(1);
    }

    ChildWorkLoop("child-2");
    _exit(0);
  }

  // --- Parent continues ---
  child_pids[1] = second_child_pid;

  // Και εδώ anti-race: Ο γονέας προσπαθεί να βάλει το 2ο παιδί στο group.
  // Αν το έκανε ήδη το παιδί, μπορεί να είναι OK. Αν αποτύχει, το τυπώνουμε ως warning.
  if (setpgid(second_child_pid, children_pgid) != 0) {
    perror("setpgid (parent setting second child) warning");
  }

  printf("[parent] PID=%ld created children: %ld, %ld in PGID=%ld\n",
      (long)getpid(),
      (long)child_pids[0],
      (long)child_pids[1],
      (long)children_pgid);

  sleep(PARENT_WAIT_SECONDS);

  // 3) Στέλνουμε σήμα σε ΟΛΟ το process group των παιδιών.
  printf("[parent] Sending signal %d to PGID=%ld (kill(-pgid, sig))\n",
      SIGNAL_TO_SEND, (long)children_pgid);

  SendSignalToProcessGroup(children_pgid, SIGNAL_TO_SEND);

  // 4) Περιμένουμε να τελειώσουν τα παιδιά.
  for (size_t i = 0; i < CHILD_COUNT; ++i) {
    int status = 0;

    if (WaitForChild(child_pids[i], &status) != 0) {
      perror("waitpid failed");
      continue;
    }

    const pid_t pid = child_pids[i];

    if (WIFEXITED(status)) {
      printf("[parent] child PID=%ld exited with code %d\n",
          (long)pid, WEXITSTATUS(status));
    } else if (WIFSIGNALED(status)) {
      printf("[parent] child PID=%ld killed by signal %d\n",
          (long)pid, WTERMSIG(status));
    } else {
      printf("[parent] child PID=%ld ended (other)\n",
          (long)pid);
    }
  }

  printf("[parent] Done.\n");
  return 0;
}