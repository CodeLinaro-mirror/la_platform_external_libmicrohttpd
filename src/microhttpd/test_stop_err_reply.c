/*
     This file is part of libmicrohttpd
     Copyright (C) 2026 Evgeny Grin (Karlson2k)

     libmicrohttpd is free software; you can redistribute it and/or modify
     it under the terms of the GNU General Public License as published
     by the Free Software Foundation; either version 2, or (at your
     option) any later version.

     libmicrohttpd is distributed in the hope that it will be useful, but
     WITHOUT ANY WARRANTY; without even the implied warranty of
     MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
     General Public License for more details.

     You should have received a copy of the GNU General Public License
     along with libmicrohttpd; see the file COPYING.  If not, write to the
     Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
     Boston, MA 02110-1301, USA.
*/
/**
 * @file test_stop_err_reply.c
 * @brief  Regression test for internal error replies during daemon shutdown
 * @author Karlson2k (Evgeny Grin)
 *
 * When #MHD_queue_response() rejects the error reply, MHD must close the
 * connection without building reply headers.
 */
#include "MHD_config.h"
#include "platform.h"
#include <microhttpd.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include <errno.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN 1
#endif /* !WIN32_LEAN_AND_MEAN */
#include <windows.h>
#endif

#ifndef WINDOWS
#include <unistd.h>
#endif

#ifdef HAVE_SIGNAL_H
#include <signal.h>
#endif /* HAVE_SIGNAL_H */

#include "mhd_sockets.h" /* only macros used */
#include "test_helpers.h"

#ifndef MHD_STATICSTR_LEN_
/**
 * Determine length of static string / macro strings at compile time.
 */
#define MHD_STATICSTR_LEN_(macro) (sizeof(macro) / sizeof(char) - 1)
#endif /* ! MHD_STATICSTR_LEN_ */

/* Could be increased to facilitate debugging */
#define TIMEOUTS_VAL 5

/**
 * The pause in milliseconds between checks of the flags
 */
#define CHECK_PAUSE_MS 20

/**
 * The maximum number of checks of a flag
 */
#define MAX_CHECKS ((TIMEOUTS_VAL * 1000) / CHECK_PAUSE_MS)

/**
 * The request with the malformed chunked body.
 * The error is detected only when the body is processed, that is after
 * the first call of the access handler.
 */
#define TEST_REQUEST \
  "POST / HTTP/1.1\r\n" \
  "Host: localhost\r\n" \
  "Transfer-Encoding: chunked\r\n" \
  "\r\n" \
  "ZZZ-not-a-chunk-size\r\n"


#if defined(HAVE___FUNC__)
#define externalErrorExit(ignore) \
    _externalErrorExit_func(NULL, __func__, __LINE__)
#define externalErrorExitDesc(errDesc) \
    _externalErrorExit_func(errDesc, __func__, __LINE__)
#define mhdErrorExitDesc(errDesc) \
    _mhdErrorExit_func(errDesc, __func__, __LINE__)
#elif defined(HAVE___FUNCTION__)
#define externalErrorExit(ignore) \
    _externalErrorExit_func(NULL, __FUNCTION__, __LINE__)
#define externalErrorExitDesc(errDesc) \
    _externalErrorExit_func(errDesc, __FUNCTION__, __LINE__)
#define mhdErrorExitDesc(errDesc) \
    _mhdErrorExit_func(errDesc, __FUNCTION__, __LINE__)
#else
#define externalErrorExit(ignore) _externalErrorExit_func(NULL, NULL, __LINE__)
#define externalErrorExitDesc(errDesc) \
  _externalErrorExit_func(errDesc, NULL, __LINE__)
#define mhdErrorExitDesc(errDesc) _mhdErrorExit_func(errDesc, NULL, __LINE__)
#endif


_MHD_NORETURN static void
_externalErrorExit_func (const char *errDesc, const char *funcName, int lineNum)
{
  if ((NULL != errDesc) && (0 != errDesc[0]))
    fprintf (stderr, "%s", errDesc);
  else
    fprintf (stderr, "System or external library call failed");
  if ((NULL != funcName) && (0 != funcName[0]))
    fprintf (stderr, " in %s", funcName);
  if (0 < lineNum)
    fprintf (stderr, " at line %d", lineNum);

  fprintf (stderr, ".\nLast errno value: %d (%s)\n", (int) errno,
           strerror (errno));
#ifdef MHD_WINSOCK_SOCKETS
  fprintf (stderr, "WSAGetLastError() value: %d\n", (int) WSAGetLastError ());
#endif /* MHD_WINSOCK_SOCKETS */
  fflush (stderr);
  exit (99);
}


_MHD_NORETURN static void
_mhdErrorExit_func (const char *errDesc, const char *funcName, int lineNum)
{
  if ((NULL != errDesc) && (0 != errDesc[0]))
    fprintf (stderr, "%s", errDesc);
  else
    fprintf (stderr, "MHD unexpected error");
  if ((NULL != funcName) && (0 != funcName[0]))
    fprintf (stderr, " in %s", funcName);
  if (0 < lineNum)
    fprintf (stderr, " at line %d", lineNum);

  fprintf (stderr, ".\nLast errno value: %d (%s)\n", (int) errno,
           strerror (errno));

  fflush (stderr);
  exit (8);
}


/**
 * Pause execution for specified number of milliseconds.
 * @param ms the number of milliseconds to sleep
 */
static void
test_sleep_ms (unsigned int ms)
{
#if defined(_WIN32)
  Sleep ((DWORD) ms);
#elif defined(HAVE_NANOSLEEP)
  struct timespec slp;
  struct timespec rmn;
  int num_retries = 0;

  slp.tv_sec = (time_t) (ms / 1000);
  slp.tv_nsec = (long) ((ms % 1000) * 1000000L);
  while (0 != nanosleep (&slp, &rmn))
  {
    if (EINTR != errno)
      externalErrorExit ();
    if (num_retries++ > 8)
      break;
    slp = rmn;
  }
#elif defined(HAVE_USLEEP)
  /* The value is always less than one second */
  usleep (ms * 1000);
#else
  (void) ms;
  externalErrorExitDesc ("No sleep function available on this system");
#endif
}


/* Global parameters */
static int verbose;                 /**< Be verbose */
static uint16_t global_port;        /**< MHD daemons listen port number */

/**
 * Set to non-zero by the access handler when it is called.
 * Weak synchronisation only: the variable is 'volatile', no real
 * inter-thread synchronisation is used. Enough for the test.
 */
static volatile int handler_called;

/**
 * Set to non-zero right before MHD_stop_daemon() is called.
 * Weak synchronisation only: the variable is 'volatile', no real
 * inter-thread synchronisation is used. Enough for the test.
 */
static volatile int daemon_stopping;

/**
 * Set to non-zero if the access handler has not detected the stop
 * of the daemon in time.
 * Read only after MHD_stop_daemon() has returned.
 */
static volatile int handler_timed_out;

/**
 * Set to non-zero if the access handler is called for the request body.
 * Read only after MHD_stop_daemon() has returned.
 */
static volatile int body_processed;


static enum MHD_Result
ahcWaitStop (void *cls,
             struct MHD_Connection *connection,
             const char *url,
             const char *method,
             const char *version,
             const char *upload_data, size_t *upload_data_size,
             void **req_cls)
{
  static int marker;
  unsigned int i;
  (void) cls;
  (void) connection;
  (void) url;
  (void) method;
  (void) version;
  (void) upload_data;

  if (&marker == *req_cls)
  {
    /* Must not happen: the request body is malformed */
    body_processed = ! 0;
    *upload_data_size = 0;
    return MHD_YES;
  }
  *req_cls = &marker;

  handler_called = ! 0;
  for (i = 0; (! daemon_stopping) && (MAX_CHECKS > i); ++i)
    test_sleep_ms (CHECK_PAUSE_MS);
  if (! daemon_stopping)
    handler_timed_out = ! 0;
  else
    test_sleep_ms (CHECK_PAUSE_MS); /* Let MHD_stop_daemon() set the flag */

  /* Continue processing of the request: MHD must process the body now */
  return MHD_YES;
}


/**
 * Connect to the daemon and send the test request.
 * @param port the port of the daemon
 * @return the connected socket
 */
static MHD_socket
send_request (uint16_t port)
{
  static const char req[] = TEST_REQUEST;
  MHD_socket sk;
  struct sockaddr_in sa;
  size_t sent;

  sk = socket (AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (MHD_INVALID_SOCKET == sk)
    externalErrorExitDesc ("Cannot create the client socket");
#ifdef MHD_socket_nosignal_
  if (! MHD_socket_nosignal_ (sk))
    externalErrorExitDesc ("Cannot suppress SIGPIPE on the client socket");
#endif /* MHD_socket_nosignal_ */

  memset (&sa, 0, sizeof(sa));
  sa.sin_family = AF_INET;
  sa.sin_port = htons (port);
  sa.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
  if (0 != connect (sk, (struct sockaddr *) &sa, sizeof(sa)))
    externalErrorExitDesc ("Cannot connect to the daemon");

  sent = 0;
  while (MHD_STATICSTR_LEN_ (req) > sent)
  {
    ssize_t res;
    res = MHD_send_ (sk, req + sent, MHD_STATICSTR_LEN_ (req) - sent);
    if (0 > res)
    {
      if (MHD_SCKT_ERR_IS_EINTR_ (MHD_socket_get_error_ ()))
        continue;
      externalErrorExitDesc ("Cannot send the request");
    }
    sent += (size_t) res;
  }
  return sk;
}


/**
 * Run the test with the specified threading mode.
 * @param test_name the name of the test for the messages
 * @param flags the threading flags for the daemon
 * @param pool_size the size of the threads pool, zero to not use the pool
 * @return zero if succeed, non-zero if failed
 */
static unsigned int
testStopErrReply (const char *test_name, unsigned int flags,
                  unsigned int pool_size)
{
  struct MHD_Daemon *d;
  uint16_t port;
  MHD_socket sk;
  unsigned int i;
  unsigned int ret;

  handler_called = 0;
  daemon_stopping = 0;
  handler_timed_out = 0;
  body_processed = 0;
  ret = 0;

  port = global_port;
  flags |= MHD_USE_AUTO;
  if (verbose)
    flags |= MHD_USE_ERROR_LOG;
  if (0 == pool_size)
    d = MHD_start_daemon (flags, port, NULL, NULL,
                          &ahcWaitStop, NULL,
                          MHD_OPTION_CONNECTION_TIMEOUT,
                          (unsigned int) TIMEOUTS_VAL,
                          MHD_OPTION_END);
  else
    d = MHD_start_daemon (flags, port, NULL, NULL,
                          &ahcWaitStop, NULL,
                          MHD_OPTION_THREAD_POOL_SIZE, pool_size,
                          MHD_OPTION_CONNECTION_TIMEOUT,
                          (unsigned int) TIMEOUTS_VAL,
                          MHD_OPTION_END);
  if (NULL == d)
    mhdErrorExitDesc ("Failed to start MHD daemon");
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port))
      mhdErrorExitDesc ("MHD_get_daemon_info() failed");
    port = dinfo->port;
  }

  sk = send_request (port);

  for (i = 0; (! handler_called) && (MAX_CHECKS > i); ++i)
    test_sleep_ms (CHECK_PAUSE_MS);
  if (! handler_called)
  {
    fprintf (stderr, "%s: the access handler has not been called.\n",
             test_name);
    ret = 1;
  }

  /* The access handler waits for this flag */
  daemon_stopping = ! 0;
  MHD_stop_daemon (d);
  (void) MHD_socket_close_ (sk);

  if (handler_timed_out)
  {
    fprintf (stderr, "%s: the access handler has not detected the start "
             "of the daemon stop.\n", test_name);
    ret = 1;
  }
  if (body_processed)
  {
    fprintf (stderr, "%s: the malformed request body has not been "
             "rejected.\n", test_name);
    ret = 1;
  }
  if ((0 == ret) && verbose)
    printf ("PASSED: %s.\n", test_name);
  return ret;
}


int
main (int argc, char *const *argv)
{
  unsigned int errorCount = 0;

  verbose = has_param (argc, argv, "-v") ||
            has_param (argc, argv, "--verbose");

  if (MHD_YES != MHD_is_feature_supported (MHD_FEATURE_THREADS))
  {
    fprintf (stderr, "The test requires threads support in MHD.\n");
    return 77;
  }
  if (MHD_YES != MHD_is_feature_supported (MHD_FEATURE_AUTOSUPPRESS_SIGPIPE))
  {
#if defined(HAVE_SIGNAL_H) && defined(SIGPIPE)
    if (SIG_ERR == signal (SIGPIPE, SIG_IGN))
      externalErrorExitDesc ("Error suppressing SIGPIPE signal");
#else  /* ! HAVE_SIGNAL_H || ! SIGPIPE */
    fprintf (stderr, "Cannot suppress SIGPIPE signal.\n");
#endif /* ! HAVE_SIGNAL_H || ! SIGPIPE */
  }

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    global_port = 0;
  else
    global_port = 4250;

  errorCount += testStopErrReply ("thread per connection",
                                  MHD_USE_INTERNAL_POLLING_THREAD
                                  | MHD_USE_THREAD_PER_CONNECTION, 0);
  errorCount += testStopErrReply ("internal polling thread",
                                  MHD_USE_INTERNAL_POLLING_THREAD, 0);
  errorCount += testStopErrReply ("thread pool",
                                  MHD_USE_INTERNAL_POLLING_THREAD, 2);

  if (0 != errorCount)
    fprintf (stderr, "Error (code: %u)\n", errorCount);
  else if (verbose)
    printf ("All tests passed.\n");
  return (0 == errorCount) ? 0 : 1;
}
