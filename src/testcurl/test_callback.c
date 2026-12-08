/*
     This file is part of libmicrohttpd
     Copyright (C) 2007, 2009, 2011 Christian Grothoff
     Copyright (C) 2014-2022 Evgeny Grin (Karlson2k)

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
 * @file test_callback.c
 * @brief Test queued and reused responses with static and callback bodies
 * @author Jan Seeger
 * @author Christian Grothoff
 * @author Karlson2k (Evgeny Grin)
 */
#include "MHD_config.h"
#include "platform.h"
#include <curl/curl.h>
#include <microhttpd.h>
#include <errno.h>
#ifdef HAVE_POSIX_THREADS
#include <pthread.h>
#endif /* HAVE_POSIX_THREADS */

/* Turn any MHD_PANIC() or failing mhd_assert() reached from this
   test into a marked, classifiable test error (TESTING.md, P5). */
#include "mhd_panic_tripwire.h"

/* The timeout of a test request, in seconds.
   Could be increased to facilitate debugging */
#ifndef MHD_TEST_TIMEOUTS_VAL
#define MHD_TEST_TIMEOUTS_VAL 5
#endif /* ! MHD_TEST_TIMEOUTS_VAL */

/* The body size must not be a multiple of BLOCK_SIZE: OVERSIZED_TAIL needs
   an incomplete last block */
static const char body[] = "Body of the response for the callback test";
#define BODY_SIZE (sizeof(body) - 1)

/* The block size of callback responses, smaller than the body */
#define BLOCK_SIZE 4

/* The declared size of responses that supply only half of it */
#define INCOMPLETE_SIZE (2 * BODY_SIZE)

/* The position where the reader fails once */
#define FAIL_POS BLOCK_SIZE

enum BodySource
{
  /* Static buffer */
  STATIC_BODY,
  /* Callback, unknown size */
  CALLBACK_BODY,
  /* Callback, ends with an error after half of the declared size */
  FAILING_CALLBACK,
  /* Callback, ends the stream after half of the declared size */
  SHORT_CALLBACK,
  /* Callback, unknown size, corrupts the buffer and fails once */
  FAILING_ONCE,
  /* Callback, known size, corrupts the buffer and fails once */
  FAILING_ONCE_SIZED,
  /* Callback, returns more data than requested for the first block */
  OVERSIZED_CALLBACK,
  /* Callback, returns more data than requested when the request covers
     the rest of the body */
  OVERSIZED_TAIL
};

/* The results of the reader that must fail the reply */
enum FailingResult
{
  RESULT_NOT_FAILING,
  /* The end of the stream for the known size */
  RESULT_EARLY_EOS,
  RESULT_ERROR,
  /* More data than requested */
  RESULT_OVERSIZED
};

enum ReplyMode
{
  /* HTTP/1.0 request */
  HTTP_1_0,
  /* HTTP/1.1 request, MHD chooses the encoding */
  HTTP_1_1,
  /* HTTP/1.1 request, the application sets the chunked encoding */
  HTTP_1_1_CHUNKED
};

static const enum ReplyMode modes[] = {
  HTTP_1_0, HTTP_1_1, HTTP_1_1_CHUNKED
};
#define MODES_NUM (sizeof(modes) / sizeof(modes[0]))

struct test_case
{
  enum BodySource source;
  enum ReplyMode mode;
  /* The block size of callback responses */
  size_t block_size;
  struct MHD_Response *shared;
  unsigned int freed;
  unsigned int handler_calls;
  /* The number of the failing results of the source kind given by
     the reader in the current reply */
  unsigned int failing_results;
  /* The end of the body part provided by valid results of the reader for
     the current response object */
  size_t provided;
  unsigned int completed;
  enum MHD_RequestTerminationCode toe;
};

struct reader
{
  struct test_case *test;
  int finished;
  int failed;
};


static uint64_t
declared_size (enum BodySource source)
{
  if ((STATIC_BODY == source) || (FAILING_ONCE_SIZED == source) ||
      (OVERSIZED_CALLBACK == source) || (OVERSIZED_TAIL == source))
    return BODY_SIZE;
  if ((FAILING_CALLBACK == source) || (SHORT_CALLBACK == source))
    return INCOMPLETE_SIZE;
  return MHD_SIZE_UNKNOWN;
}


/* The failing result given by the source */
static enum FailingResult
failing_result (enum BodySource source)
{
  if (SHORT_CALLBACK == source)
    return RESULT_EARLY_EOS;
  if ((FAILING_CALLBACK == source) || (FAILING_ONCE == source) ||
      (FAILING_ONCE_SIZED == source))
    return RESULT_ERROR;
  if ((OVERSIZED_CALLBACK == source) || (OVERSIZED_TAIL == source))
    return RESULT_OVERSIZED;
  return RESULT_NOT_FAILING;
}


static ssize_t
get_body_part (struct reader *reader, uint64_t pos, char *buf, size_t max)
{
  const enum BodySource source = reader->test->source;
  size_t len;

  if (((FAILING_ONCE == source) || (FAILING_ONCE_SIZED == source)) &&
      ! reader->failed)
  {
    if (FAIL_POS <= pos)
    {
      reader->failed = 1;
      /* The buffer may be overwritten before an error is reported */
      memset (buf, 'X', max);
      return MHD_CONTENT_READER_END_WITH_ERROR;
    }
    len = FAIL_POS - (size_t) pos; /* Stop at the failure position */
  }
  else if (BODY_SIZE <= pos)
    return (FAILING_CALLBACK == source) ?
           MHD_CONTENT_READER_END_WITH_ERROR : MHD_CONTENT_READER_END_OF_STREAM;
  else
    len = BODY_SIZE - (size_t) pos;
  if (max < len)
    len = max;
  memcpy (buf, body + (size_t) pos, len);
  if ((OVERSIZED_CALLBACK == source) ||
      ((OVERSIZED_TAIL == source) && (len == BODY_SIZE - (size_t) pos)))
    return (ssize_t) (max + 1); /* More than requested */
  return (ssize_t) len;
}


static ssize_t
read_body (void *cls, uint64_t pos, char *buf, size_t max)
{
  struct reader *reader = (struct reader *) cls;
  struct test_case *test = reader->test;
  enum FailingResult kind;
  ssize_t ret;

  /* A shared reader can be called again by a later request. */
  if ((NULL == test->shared) && reader->finished)
  {
    fprintf (stderr, "Content reader called after end of stream\n");
    abort ();
  }
  ret = get_body_part (reader, pos, buf, max);
  /* Classify the actual result */
  if (MHD_CONTENT_READER_END_WITH_ERROR == ret)
    kind = RESULT_ERROR;
  else if (MHD_CONTENT_READER_END_OF_STREAM == ret)
    kind = (MHD_SIZE_UNKNOWN == declared_size (test->source)) ?
           RESULT_NOT_FAILING : RESULT_EARLY_EOS;
  else if (max < (size_t) ret)
    kind = RESULT_OVERSIZED;
  else
  {
    if (test->provided < (size_t) pos + (size_t) ret)
      test->provided = (size_t) pos + (size_t) ret;
    return ret;
  }
  reader->finished = 1; /* Each of these results ends the stream */
  if ((RESULT_NOT_FAILING != kind) && (failing_result (test->source) == kind))
    ++test->failing_results;
  return ret;
}


static void
free_reader (void *cls)
{
  struct reader *reader = (struct reader *) cls;
  ++reader->test->freed;
  free (reader);
}


/**
 * Create the response for the source and the block size set in @a test.
 * @return the response, NULL if MHD has refused to create it
 */
static struct MHD_Response *
create_response (struct test_case *test)
{
  struct reader *reader;
  struct MHD_Response *r;

  test->provided = (STATIC_BODY == test->source) ? BODY_SIZE : 0;
  if (STATIC_BODY == test->source)
    return MHD_create_response_from_buffer_static (BODY_SIZE, body);
  reader = (struct reader *) calloc (1, sizeof (*reader));
  if (NULL == reader)
  {
    fprintf (stderr, "calloc() failed.\n");
    fflush (stderr);
    exit (99);
  }
  reader->test = test;
  r = MHD_create_response_from_callback (declared_size (test->source),
                                         test->block_size, &read_body, reader,
                                         &free_reader);
  if (NULL == r)
    free (reader);
  return r;
}


/**
 * Add the headers required by the reply mode set in @a test.
 * @return zero on success, non-zero on error
 */
static int
add_mode_headers (const struct test_case *test, struct MHD_Response *r)
{
  if ((HTTP_1_1_CHUNKED == test->mode) &&
      (MHD_YES != MHD_add_response_header (r, MHD_HTTP_HEADER_TRANSFER_ENCODING,
                                           "chunked")))
  {
    fprintf (stderr, "Failed to add \"Transfer-Encoding: chunked\"\n");
    return 1;
  }
  return 0;
}


/**
 * Create the response for the source, the block size and the reply mode set
 * in @a test.
 * @return the response, NULL on error
 */
static struct MHD_Response *
make_response (struct test_case *test)
{
  struct MHD_Response *r;

  r = create_response (test);
  if ((NULL != r) && (0 != add_mode_headers (test, r)))
  {
    MHD_destroy_response (r);
    return NULL;
  }
  return r;
}


static void
request_completed (void *cls,
                   struct MHD_Connection *connection,
                   void **req_cls,
                   enum MHD_RequestTerminationCode toe)
{
  struct test_case *test = (struct test_case *) cls;

  (void) connection; /* Unused. Silent compiler warning. */
  (void) req_cls;
  ++test->completed;
  test->toe = toe;
}


static enum MHD_Result
callback (void *cls,
          struct MHD_Connection *connection,
          const char *url,
          const char *method,
          const char *version,
          const char *upload_data,
          size_t *upload_data_size,
          void **req_cls)
{
  struct test_case *test = (struct test_case *) cls;
  struct MHD_Response *r;
  enum MHD_Result ret;

  (void) url;                          /* Unused. Silent compiler warning. */
  (void) method;
  (void) version;
  (void) upload_data; /* Unused. Silent compiler warning. */
  (void) upload_data_size;

  ++test->handler_calls;
  if (NULL == *req_cls)
  {
    *req_cls = test;
    return MHD_YES;
  }
  if (test != *req_cls)
  {
    fprintf (stderr, "Unexpected request context in access handler\n");
    return MHD_NO;
  }
  if (NULL != test->shared)
    return MHD_queue_response (connection, MHD_HTTP_OK, test->shared);
  r = make_response (test);
  if (NULL == r)
    return MHD_NO;
  ret = MHD_queue_response (connection, MHD_HTTP_OK, r);
  MHD_destroy_response (r);
  if ((MHD_YES == ret) && (0 != test->freed))
  {
    fprintf (stderr, "Reader freed while its response was queued\n");
    abort ();
  }
  return ret;
}


struct reply_info
{
  /* The result of the transfer */
  CURLcode result;
  /* The value of "Content-Length", -1 if the header has not been received,
     -2 if the header is invalid or repeated */
  long length;
  /* Set if the complete header section has been received */
  int headers_complete;
  /* Set if "Transfer-Encoding: chunked" has been received,
     -1 if the header is invalid or repeated */
  int chunked;
  /* The number of the received body bytes */
  size_t received;
  /* Set if the received data does not match the body */
  int invalid;
};


static size_t
check_body (void *ptr, size_t size, size_t nmemb, void *ctx)
{
  struct reply_info *info = (struct reply_info *) ctx;
  size_t len = size * nmemb;
  if ((len > BODY_SIZE - info->received) ||
      (0 != memcmp (ptr, body + info->received, len)))
  {
    info->invalid = 1;
    return 0;
  }
  info->received += len;
  return len;
}


/**
 * Compare the start of the header line with the lowercase text,
 * ignoring the case of the line.
 * @return non-zero if the line starts with the text
 */
static int
starts_caseless (const char *line, size_t len, const char *text,
                 size_t text_len)
{
  size_t i;

  if (len < text_len)
    return 0;
  for (i = 0; i < text_len; ++i)
  {
    char c = line[i];
    if (('A' <= c) && ('Z' >= c))
      c = (char) (c - 'A' + 'a');
    if (text[i] != c)
      return 0;
  }
  return 1;
}


/**
 * Parse the value of "Content-Length": a single SP, the digits and CRLF.
 * @return the value, -2 if the value is invalid
 */
static long
parse_length (const char *value, size_t len)
{
  long length = 0;
  size_t i;

  /* Limit the number of digits to fit the value into the 'long' type */
  if ((4 > len) || (12 < len) || (' ' != value[0]) ||
      ('\r' != value[len - 2]) || ('\n' != value[len - 1]))
    return -2;
  for (i = 1; i < len - 2; ++i)
  {
    if (('0' > value[i]) || ('9' < value[i]))
      return -2;
    length = length * 10 + (value[i] - '0');
  }
  return length;
}


static size_t
check_header (char *ptr, size_t size, size_t nmemb, void *ctx)
{
  static const char te_name[] = "transfer-encoding:";
  static const char te_line[] = "transfer-encoding: chunked\r\n";
  static const char cl_name[] = "content-length:";
  struct reply_info *info = (struct reply_info *) ctx;
  const size_t len = size * nmemb;

  if (info->headers_complete)
    return len; /* The trailer section */
  if ((2 == len) && ('\r' == ptr[0]) && ('\n' == ptr[1]))
    info->headers_complete = 1;
  else if (starts_caseless (ptr, len, te_name, sizeof(te_name) - 1))
  {
    /* The whole line must match, the header must not be repeated */
    if ((0 == info->chunked) && (sizeof(te_line) - 1 == len) &&
        starts_caseless (ptr, len, te_line, sizeof(te_line) - 1))
      info->chunked = 1;
    else
      info->chunked = -1;
  }
  else if (starts_caseless (ptr, len, cl_name, sizeof(cl_name) - 1))
  {
    if (-1 != info->length)
      info->length = -2; /* Repeated */
    else
      info->length = parse_length (ptr + sizeof(cl_name) - 1,
                                   len - (sizeof(cl_name) - 1));
  }
  return len;
}


struct expected
{
  /* The value of "Content-Length", -1 if the header must not be sent */
  long length;
  /* Non-zero if the reply must use the chunked encoding */
  int chunked;
  /* Non-zero if the reply must fail */
  int must_fail;
  /* Non-zero if the client can detect an incomplete reply */
  int detectable;
  /* Non-zero if the reader must give exactly one failing result of
     the source kind */
  int failing_once;
};


static void
get_expected (enum BodySource source, enum ReplyMode mode, int reuse,
              unsigned int request, struct expected *e)
{
  const uint64_t size = declared_size (source);
  const int fails_once = (FAILING_ONCE == source) ||
                         (FAILING_ONCE_SIZED == source);

  /* "Content-Length" for the known size, the chunked encoding for HTTP/1.1
     and the unknown size (see MHD_queue_response()) or if it is set by
     the application (see MHD_add_response_header()) */
  e->chunked = (HTTP_1_1_CHUNKED == mode) ||
               ((HTTP_1_1 == mode) && (MHD_SIZE_UNKNOWN == size));
  e->length = (e->chunked || (MHD_SIZE_UNKNOWN == size)) ? -1L : (long) size;
  /* An error aborts only the current reply; the end of the stream before
     the declared size and a result larger than requested are errors
     (see MHD_ContentReaderCallback) */
  e->must_fail = (FAILING_CALLBACK == source) ||
                 (SHORT_CALLBACK == source) ||
                 (OVERSIZED_CALLBACK == source) ||
                 (OVERSIZED_TAIL == source) ||
                 (fails_once && ((! reuse) || (0 == request)));
  /* Without both the size and the chunked encoding the client cannot detect
     an incomplete reply (RFC 9112, Section 8) */
  e->detectable = (MHD_SIZE_UNKNOWN != size) || e->chunked;
  /* The first use of the response object must reach the failing result;
     later replies may use the data cached by MHD */
  e->failing_once = e->must_fail && ((! reuse) || (0 == request));
}


static int
test_request (struct MHD_Daemon *d, uint16_t port, int http_1_1,
              struct reply_info *info)
{
  fd_set rs;
  fd_set ws;
  fd_set es;
  MHD_socket maxsock;
#ifdef MHD_WINSOCK_SOCKETS
  int maxposixs; /* Max socket number unused on W32 */
#else  /* MHD_POSIX_SOCKETS */
#define maxposixs maxsock
#endif /* MHD_POSIX_SOCKETS */
  CURL *c;
  CURLM *multi;
  CURLMcode mret;
  struct CURLMsg *msg;
  int running;
  struct timeval tv;
  int extra;
  int result = 0;

  memset (info, 0, sizeof(*info));
  info->length = -1;
  c = curl_easy_init ();
  if (NULL == c)
    return 99;
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &check_body);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, info);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, info);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_HTTP_VERSION,
                    (long) (http_1_1 ?
                            CURL_HTTP_VERSION_1_1 : CURL_HTTP_VERSION_1_0));
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  multi = curl_multi_init ();
  if (multi == NULL)
  {
    curl_easy_cleanup (c);
    return 99;
  }
  mret = curl_multi_add_handle (multi, c);
  if (mret != CURLM_OK)
  {
    curl_multi_cleanup (multi);
    curl_easy_cleanup (c);
    return 99;
  }
  extra = 10;
  while ( (c != NULL) || (--extra > 0) )
  {
    maxsock = MHD_INVALID_SOCKET;
    maxposixs = -1;
    FD_ZERO (&ws);
    FD_ZERO (&rs);
    FD_ZERO (&es);
    curl_multi_perform (multi, &running);
    if (NULL != multi)
    {
      mret = curl_multi_fdset (multi, &rs, &ws, &es, &maxposixs);
      if (mret != CURLM_OK)
      {
        curl_multi_remove_handle (multi, c);
        curl_multi_cleanup (multi);
        curl_easy_cleanup (c);
        return 99;
      }
    }
    if (MHD_YES !=
        MHD_get_fdset (d, &rs, &ws, &es, &maxsock))
    {
      curl_multi_remove_handle (multi, c);
      curl_multi_cleanup (multi);
      curl_easy_cleanup (c);
      return 4;
    }
    tv.tv_sec = 0;
    tv.tv_usec = 1000;
    if (-1 == select (maxposixs + 1, &rs, &ws, &es, &tv))
    {
#ifdef MHD_POSIX_SOCKETS
      if (EINTR != errno)
      {
        fprintf (stderr, "Unexpected select() error: %d. Line: %d\n",
                 (int) errno, __LINE__);
        fflush (stderr);
        exit (99);
      }
#else
      if ((WSAEINVAL != WSAGetLastError ()) ||
          (0 != rs.fd_count) || (0 != ws.fd_count) || (0 != es.fd_count) )
      {
        fprintf (stderr, "Unexpected select() error: %d. Line: %d\n",
                 (int) WSAGetLastError (), __LINE__);
        fflush (stderr);
        exit (99);
      }
      Sleep (1);
#endif
    }
    if (NULL != multi)
    {
      curl_multi_perform (multi, &running);
      if (0 == running)
      {
        int pending;
        int done = 0;
        while (NULL != (msg = curl_multi_info_read (multi, &pending)))
        {
          if (msg->msg == CURLMSG_DONE)
          {
            done = 1;
            info->result = msg->data.result;
          }
        }
        if (! done)
        {
          fprintf (stderr, "Missing transfer result from libcurl\n");
          result = 1;
        }
        curl_multi_remove_handle (multi, c);
        curl_multi_cleanup (multi);
        curl_easy_cleanup (c);
        c = NULL;
        multi = NULL;
      }
    }
    MHD_run (d);
  }
  return result;
}


/**
 * Check the reply and its completion against the expectations.
 * @return zero if the reply is valid, non-zero otherwise
 */
static int
check_reply (const struct expected *e, const struct reply_info *info,
             const struct test_case *test)
{
  if (info->invalid)
  {
    fprintf (stderr, "Received data does not match the body\n");
    return 1;
  }
  if (test->provided < info->received)
  {
    fprintf (stderr, "Received %lu body bytes, the reader provided %lu\n",
             (unsigned long) info->received, (unsigned long) test->provided);
    return 1;
  }
  if (1 != test->completed)
  {
    fprintf (stderr, "Expected one request completion, got %u\n",
             test->completed);
    return 1;
  }
  if (e->failing_once && (1 != test->failing_results))
  {
    fprintf (stderr, "Expected one failing result of the reader, got %u\n",
             test->failing_results);
    return 1;
  }
  if (e->must_fail)
  {
    if (MHD_REQUEST_TERMINATED_COMPLETED_OK == test->toe)
    {
      fprintf (stderr, "The failed reply was reported as completed\n");
      return 1;
    }
    /* An error of the reader closes the connection immediately
       (see MHD_ContentReaderCallback): the client must not time out */
    if (CURLE_OPERATION_TIMEDOUT == info->result)
    {
      fprintf (stderr, "The failed reply was not closed before "
               "the client timeout\n");
      return 1;
    }
    if (e->detectable && (CURLE_OK == info->result))
    {
      fprintf (stderr, "The client received the failed reply as complete\n");
      return 1;
    }
  }
  else if ((CURLE_OK != info->result) || (BODY_SIZE != info->received) ||
           (MHD_REQUEST_TERMINATED_COMPLETED_OK != test->toe) ||
           ! info->headers_complete)
  {
    fprintf (stderr, "Expected a complete reply, got curl result %d (%s), "
             "%lu body bytes, termination code %d\n",
             (int) info->result, curl_easy_strerror (info->result),
             (unsigned long) info->received, (int) test->toe);
    return 1;
  }
  /* A failed reply may end before the end of the header section */
  if (! info->headers_complete)
    return 0;
  if (e->length != info->length)
  {
    fprintf (stderr, "Expected Content-Length %ld, got %ld\n",
             e->length, info->length);
    return 1;
  }
  if (0 > info->chunked)
  {
    fprintf (stderr, "Invalid or repeated \"Transfer-Encoding\"\n");
    return 1;
  }
  if ((0 != e->chunked) != (0 != info->chunked))
  {
    fprintf (stderr, "\"Transfer-Encoding: chunked\" was %sexpected\n",
             e->chunked ? "" : "not ");
    return 1;
  }
  return 0;
}


static const char *
source_name (enum BodySource source)
{
  if (STATIC_BODY == source)
    return "Static";
  if (CALLBACK_BODY == source)
    return "Callback";
  if (FAILING_CALLBACK == source)
    return "Failing callback";
  if (SHORT_CALLBACK == source)
    return "Short callback";
  if (FAILING_ONCE == source)
    return "Once failing callback";
  if (FAILING_ONCE_SIZED == source)
    return "Once failing sized callback";
  if (OVERSIZED_CALLBACK == source)
    return "Oversized callback";
  return "Oversized tail callback";
}


static const char *
mode_name (enum ReplyMode mode)
{
  if (HTTP_1_0 == mode)
    return "HTTP/1.0";
  if (HTTP_1_1 == mode)
    return "HTTP/1.1";
  return "HTTP/1.1 forced chunked";
}


/**
 * Get and check the replies with the source and the mode set in @a test.
 * If @a reuse is non-zero, all the replies use @a test->shared, which is
 * destroyed at the end.
 * @return zero on success, non-zero on error
 */
static int
test_replies (struct MHD_Daemon *d, uint16_t port, struct test_case *test,
              int reuse)
{
  const enum BodySource source = test->source;
  const enum ReplyMode mode = test->mode;
  unsigned int i;
  int result = 0;

  for (i = 0; i < (reuse ? 2U : 1U); ++i)
  {
    struct expected e;
    struct reply_info info;

    get_expected (source, mode, reuse, i, &e);
    test->handler_calls = 0;
    test->failing_results = 0;
    test->completed = 0;
    result = test_request (d, port, HTTP_1_0 != mode, &info);
    if ((0 == result) && (0 != check_reply (&e, &info, test)))
      result = 1;
    if (2 != test->handler_calls)
    {
      fprintf (stderr, "Expected two access handler calls, got %u\n",
               test->handler_calls);
      if (0 == result)
        result = 1;
    }
    if (0 != result)
    {
      fprintf (stderr, "%s response, %s, %s, request %u failed\n",
               source_name (source), reuse ? "shared" : "single use",
               mode_name (mode), i + 1);
      break;
    }
    if (test->freed != ((reuse || (STATIC_BODY == source)) ? 0U : 1U))
    {
      fprintf (stderr, "Unexpected reader cleanup count after request %u\n",
               i + 1);
      result = 1;
      break;
    }
  }
  if (reuse)
  {
    MHD_destroy_response (test->shared);
    test->shared = NULL;
    if ((STATIC_BODY != source) && (1 != test->freed))
    {
      fprintf (stderr, "Expected one cleanup after final response release\n");
      result = 1;
    }
  }
  return result;
}


static int
test_responses (struct MHD_Daemon *d, uint16_t port, struct test_case *test,
                enum BodySource source, int reuse, enum ReplyMode mode)
{
  test->source = source;
  test->mode = mode;
  test->freed = 0;
  if (reuse)
  {
    test->shared = make_response (test);
    if (NULL == test->shared)
      return 1;
  }
  return test_replies (d, port, test, reuse);
}


/**
 * Check responses with huge block sizes: the creation must be refused or,
 * if not refused, the response must work correctly.
 * The check is more effective with sanitisers.
 * @return zero on success, non-zero on error
 */
static int
test_huge_block_size (struct MHD_Daemon *d, uint16_t port,
                      struct test_case *test)
{
  static const size_t block_sizes[] = { (size_t) -1, (size_t) -32 };
  unsigned int i;
  unsigned int m;
  int result = 0;

  for (i = 0;
       (0 == result) && (i < sizeof(block_sizes) / sizeof(block_sizes[0]));
       ++i)
  {
    for (m = 0; (0 == result) && (m < MODES_NUM); ++m)
    {
      test->block_size = block_sizes[i];
      test->source = CALLBACK_BODY;
      test->mode = modes[m];
      test->freed = 0;
      test->shared = create_response (test);
      if (NULL == test->shared)
        continue;
      if (0 != add_mode_headers (test, test->shared))
      {
        MHD_destroy_response (test->shared);
        test->shared = NULL;
        result = 1;
        break;
      }
      result = test_replies (d, port, test, 1);
    }
  }
  test->block_size = BLOCK_SIZE;
  return result;
}


#ifdef HAVE_POSIX_THREADS
/* The watchdog terminates the test if the test thread is blocked forever.
   For example, a response mutex left locked blocks MHD_run() when the mutex
   is locked again in the same thread.
   The watchdog is used whenever POSIX threads are available, whatever
   threads MHD uses. */

/* The watchdog timeout, in seconds */
#define WATCHDOG_TIMEOUT (MHD_TEST_TIMEOUTS_VAL * 12)

static pthread_mutex_t watchdog_mutex;
static int watchdog_stop;
static int watchdog_started;
static pthread_t watchdog_tid;


/**
 * Pause the calling thread for 100 milliseconds or less, if interrupted.
 */
static void
sleep_100ms (void)
{
#if defined(_WIN32)
  Sleep (100);
#elif defined(HAVE_NANOSLEEP)
  struct timespec ts;
  ts.tv_sec = 0;
  ts.tv_nsec = 100000000L;
  (void) nanosleep (&ts, NULL);
#elif defined(HAVE_USLEEP)
  usleep (100000); /* The return value could be void */
#else
  struct timeval tv;
  tv.tv_sec = 0;
  tv.tv_usec = 100000;
  (void) select (0, NULL, NULL, NULL, &tv);
#endif
}


static void *
thread_watchdog (void *param)
{
  unsigned int steps;

  (void) param; /* Unused. Silent compiler warning. */
  for (steps = 0; steps < (unsigned int) WATCHDOG_TIMEOUT * 10U; ++steps)
  {
    int stop;

    sleep_100ms ();
    pthread_mutex_lock (&watchdog_mutex);
    stop = watchdog_stop;
    pthread_mutex_unlock (&watchdog_mutex);
    if (stop)
      return NULL;
  }
  fprintf (stderr, "The test has not finished in %u seconds.\n",
           (unsigned int) WATCHDOG_TIMEOUT);
  fflush (stderr);
  _exit (16);
  return NULL;
}


static void
start_watchdog (void)
{
  if (0 != pthread_mutex_init (&watchdog_mutex, NULL))
  {
    fprintf (stderr, "Failed to initialise the watchdog mutex, "
             "continuing without the watchdog.\n");
    return;
  }
  if (0 != pthread_create (&watchdog_tid, NULL, &thread_watchdog, NULL))
  {
    fprintf (stderr, "Failed to start the watchdog, continuing without it.\n");
    (void) pthread_mutex_destroy (&watchdog_mutex);
    return;
  }
  watchdog_started = 1;
}


static void
stop_watchdog (void)
{
  if (! watchdog_started)
    return;
  pthread_mutex_lock (&watchdog_mutex);
  watchdog_stop = 1;
  pthread_mutex_unlock (&watchdog_mutex);
  if (0 != pthread_join (watchdog_tid, NULL))
  {
    fprintf (stderr, "Failed to stop the watchdog.\n");
    return; /* The watchdog thread may still use the mutex */
  }
  if (0 != pthread_mutex_destroy (&watchdog_mutex))
    fprintf (stderr, "Failed to destroy the watchdog mutex.\n");
}


#else  /* ! HAVE_POSIX_THREADS */
#define start_watchdog() ((void) 0)
#define stop_watchdog() ((void) 0)
#endif /* ! HAVE_POSIX_THREADS */


static void
test_global_init (void)
{
  if (0 != curl_global_init (CURL_GLOBAL_WIN32))
  {
    fprintf (stderr, "curl_global_init() failed.\n");
    fflush (stderr);
    exit (99);
  }
}


static void
test_global_cleanup (void)
{
  curl_global_cleanup ();
}


int
main (int argc, char **argv)
{
  struct test_case test;
  struct MHD_Daemon *d;
  uint16_t port;
  static const enum BodySource sources[] = {
    STATIC_BODY, CALLBACK_BODY, FAILING_CALLBACK, SHORT_CALLBACK,
    FAILING_ONCE, FAILING_ONCE_SIZED, OVERSIZED_CALLBACK, OVERSIZED_TAIL
  };
  unsigned int i;
  unsigned int m;
  int reuse;
  int result;

  (void) argc; (void) argv;
  memset (&test, 0, sizeof(test));
  test.block_size = BLOCK_SIZE;
  test_global_init ();
  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
    port = 1140;
  d = MHD_start_daemon (MHD_USE_NO_THREAD_SAFETY, port, NULL, NULL,
                        &callback, &test,
                        MHD_OPTION_APP_FD_SETSIZE, (int) FD_SETSIZE,
                        MHD_OPTION_NOTIFY_COMPLETED, &request_completed, &test,
                        MHD_OPTION_END);
  if (NULL == d)
  {
    test_global_cleanup ();
    return 32;
  }
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port))
    {
      MHD_stop_daemon (d);
      test_global_cleanup ();
      return 48;
    }
    port = dinfo->port;
  }
  start_watchdog ();
  result = test_huge_block_size (d, port, &test);
  for (m = 0; (0 == result) && (m < MODES_NUM); ++m)
  {
    for (reuse = 0; (0 == result) && (reuse <= 1); ++reuse)
      for (i = 0; (0 == result) && (i < sizeof(sources) / sizeof(sources[0]));
           ++i)
        result = test_responses (d, port, &test, sources[i], reuse, modes[m]);
  }
  /* Stopping can lock the response mutex as well */
  MHD_stop_daemon (d);
  stop_watchdog ();
  test_global_cleanup ();
  return result;
}
