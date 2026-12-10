/*
     This file is part of libmicrohttpd
     Copyright (C) 2007-2021 Christian Grothoff
     Copyright (C) 2014-2022 Evgeny Grin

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
 * @file test_get_iovec.c
 * @brief  Testcase for libmicrohttpd response from scatter/gather array
 * @author Christian Grothoff
 * @author Karlson2k (Evgeny Grin)
 * @author Lawrence Sebald
 */

/*
 * This test is largely derived from the test_get_sendfile.c file, with the
 * daemon using MHD_create_response_from_iovec instead of working from an fd.
 */

#include "mhd_options.h"
#include "platform.h"
#include <curl/curl.h>
#include <microhttpd.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <fcntl.h>
#ifdef HAVE_STDBOOL_H
#include <stdbool.h>
#endif
#include <errno.h>
#include "mhd_sockets.h"
#include "mhd_has_in_name.h"

/* Turn any MHD_PANIC() or failing mhd_assert() reached from this
   test into a marked, classifiable test error (TESTING.md, P5). */
#include "mhd_panic_tripwire.h"

#ifndef WINDOWS
#include <sys/socket.h>
#include <unistd.h>
#endif

#if defined(MHD_CPU_COUNT) && (MHD_CPU_COUNT + 0) < 2
#undef MHD_CPU_COUNT
#endif
#if ! defined(MHD_CPU_COUNT)
#define MHD_CPU_COUNT 2
#endif

/* The connection memory pool size for the small pool test */
#define SMALL_POOL_SIZE ((sizeof(void *) > 8) ? 2048 : 1024)

/* The size of one element of the reply, scaled with the small pool size:
   the reply is much larger than the pool */
#define TESTSTR_IOVLEN (20 * SMALL_POOL_SIZE)
#define TESTSTR_IOVCNT 20
#define TESTSTR_SIZE   (TESTSTR_IOVCNT * TESTSTR_IOVLEN)

/* The timeout of a test request, in seconds.
   Could be increased to facilitate debugging */
#ifndef MHD_TEST_TIMEOUTS_VAL
#define MHD_TEST_TIMEOUTS_VAL 10
#endif /* ! MHD_TEST_TIMEOUTS_VAL */

/* The number of replies with the same response object */
#define SHARED_REPLIES 3

/* The footer of the replies, sent only with the chunked encoding */
#define TEST_FOOTER_NAME "X-Test-Footer"
#define TEST_FOOTER_VALUE "done"

/* The number of elements of the reply with many elements.
   The number is much larger than the limit of elements for a single
   vector send call on any known platform. */
#define MANY_IOVCNT (256U * 1024U)

/* The data of every element of the reply with many elements:
   all elements point to the same memory */
static const char many_elem[] = "01234";
#define MANY_ELEM_LEN (sizeof(many_elem) - 1)
#define MANY_SIZE     ((size_t) MANY_IOVCNT * MANY_ELEM_LEN)

/* The connection memory pool size for the reply with many elements.
   The elements of the reply may be tracked in the connection memory pool,
   the pool must be large enough for all of them. */
#define MANY_POOL_SIZE \
        ((size_t) MANY_IOVCNT * sizeof(struct MHD_IoVec) + 64 * 1024)

static int oneone;

/* Non-zero if the application sets the chunked encoding */
static int use_chunked;

static int readbuf[TESTSTR_SIZE * 2 / sizeof(int)];

/* The number of cleanups of the non-contiguous response data */
static unsigned int ncont_freed;

/* The response for the shared response test */
static struct MHD_Response *shared_response;

struct CBC
{
  char *buf;
  size_t pos;
  size_t size;
  /* Set if the complete header section has been received */
  int headers_complete;
  /* Set if "Transfer-Encoding: chunked" has been received,
     -1 if the header is invalid or repeated */
  int chunked;
  /* The value of "Content-Length", -1 if the header has not been received,
     -2 if the header is invalid or repeated */
  long length;
  /* The number of the test footers in the header section */
  unsigned int footers_in_headers;
  /* The number of the test footers in the trailer section */
  unsigned int footers;
  /* The number of the test footers with a wrong value */
  unsigned int bad_footers;
};


static void
init_cbc (struct CBC *cbc)
{
  memset (cbc, 0, sizeof(*cbc));
  cbc->buf = (char *) readbuf;
  cbc->size = sizeof(readbuf);
  cbc->length = -1;
}


static size_t
copyBuffer (void *ptr, size_t size, size_t nmemb, void *ctx)
{
  struct CBC *cbc = (struct CBC *) ctx;

  if (cbc->pos + size * nmemb > cbc->size)
    _exit (7);                   /* overflow */
  memcpy (&cbc->buf[cbc->pos], ptr, size * nmemb);
  cbc->pos += size * nmemb;
  return size * nmemb;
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
  /* TEST_FOOTER_NAME in lowercase */
  static const char footer_name[] = "x-test-footer:";
  static const char footer_value[] = " " TEST_FOOTER_VALUE "\r\n";
  struct CBC *cbc = (struct CBC *) ctx;
  const size_t len = size * nmemb;

  if ((2 == len) && ('\r' == ptr[0]) && ('\n' == ptr[1]))
    cbc->headers_complete = 1;
  else if (starts_caseless (ptr, len, footer_name, sizeof(footer_name) - 1))
  {
    if (! cbc->headers_complete)
      ++cbc->footers_in_headers;
    else
    {
      ++cbc->footers;
      /* The field name is case-insensitive, the value must be exact */
      if ((sizeof(footer_name) - 1 + sizeof(footer_value) - 1 != len) ||
          (0 != memcmp (ptr + sizeof(footer_name) - 1, footer_value,
                        sizeof(footer_value) - 1)))
        ++cbc->bad_footers;
    }
  }
  else if (cbc->headers_complete)
  {
    /* Other fields of the trailer section are not checked */
  }
  else if (starts_caseless (ptr, len, te_name, sizeof(te_name) - 1))
  {
    /* The whole line must match, the header must not be repeated */
    if ((0 == cbc->chunked) && (sizeof(te_line) - 1 == len) &&
        starts_caseless (ptr, len, te_line, sizeof(te_line) - 1))
      cbc->chunked = 1;
    else
      cbc->chunked = -1;
  }
  else if (starts_caseless (ptr, len, cl_name, sizeof(cl_name) - 1))
  {
    if (-1 != cbc->length)
      cbc->length = -2; /* Repeated */
    else
      cbc->length = parse_length (ptr + sizeof(cl_name) - 1,
                                  len - (sizeof(cl_name) - 1));
  }
  return len;
}


/**
 * Check the reply headers and footers.
 * @param cbc the received reply
 * @param size the expected size of the reply body
 * @return zero on success, 4194304 otherwise
 */
static unsigned int
check_headers_n (const struct CBC *cbc, size_t size)
{
  /* The chunked encoding is not used for HTTP/1.0 clients
     (see MHD_add_response_header()) */
  const int chunked = use_chunked && oneone;
  /* "Content-Length" must not be sent with "Transfer-Encoding"
     (RFC 9112, Section 6.2) */
  const long length = chunked ? -1L : (long) size;
  /* The footers are sent only with the chunked encoding */
  const unsigned int footers = chunked ? 1U : 0U;

  if (! cbc->headers_complete)
    fprintf (stderr, "The header section is incomplete\n");
  else if (0 > cbc->chunked)
    fprintf (stderr, "Invalid or repeated \"Transfer-Encoding\"\n");
  else if ((0 != chunked) != (0 != cbc->chunked))
    fprintf (stderr, "\"Transfer-Encoding: chunked\" was %sexpected\n",
             chunked ? "" : "not ");
  else if (length != cbc->length)
    fprintf (stderr, "Expected Content-Length %ld, got %ld\n",
             length, cbc->length);
  else if (0 != cbc->footers_in_headers)
    fprintf (stderr, "The test footer was sent in the header section\n");
  else if (0 != cbc->bad_footers)
    fprintf (stderr, "The test footer was sent with a wrong value\n");
  else if (footers != cbc->footers)
    fprintf (stderr, "Expected %u test footers, got %u\n",
             footers, cbc->footers);
  else
    return 0;
  return 4194304;
}


/**
 * Check the reply headers and footers of the reply with the test string.
 * @return zero on success, 4194304 otherwise
 */
static unsigned int
check_headers (const struct CBC *cbc)
{
  return check_headers_n (cbc, TESTSTR_SIZE);
}


/**
 * The state of the check of the reply body with many elements
 */
struct ManyCheck
{
  /* The number of received bytes */
  size_t pos;
  /* Set if any received byte is wrong */
  int bad;
};


static size_t
check_many_data (void *ptr, size_t size, size_t nmemb, void *ctx)
{
  struct ManyCheck *mc = (struct ManyCheck *) ctx;
  const char *const data = (const char *) ptr;
  const size_t len = size * nmemb;
  size_t i;

  for (i = 0; i < len; ++i)
  {
    if (many_elem[(mc->pos + i) % MANY_ELEM_LEN] != data[i])
      mc->bad = 1;
  }
  mc->pos += len;
  return len;
}


static void
iov_free_callback (void *cls)
{
  free (cls);
}


struct iovncont_data
{
  void *ptrs[TESTSTR_IOVCNT];
};

static void
iovncont_free_callback (void *cls)
{
  struct iovncont_data *data = (struct iovncont_data *) cls;
  unsigned int i;

  for (i = 0; i < TESTSTR_IOVCNT; ++i)
    free (data->ptrs[i]);
  free (data);
  ++ncont_freed;
}


/**
 * Add the test footer and, if required, the chunked encoding.
 * @param response the response to set up, aborts if NULL
 */
static void
setup_response (struct MHD_Response *response)
{
  if (NULL == response)
    abort ();
  if (MHD_YES != MHD_add_response_footer (response, TEST_FOOTER_NAME,
                                          TEST_FOOTER_VALUE))
    abort ();
  if (use_chunked &&
      (MHD_YES != MHD_add_response_header (response,
                                           MHD_HTTP_HEADER_TRANSFER_ENCODING,
                                           "chunked")))
    abort ();
}


static int
check_read_data (const void *ptr, size_t len)
{
  const int *buf;
  size_t i;

  if (len % sizeof(int))
    return -1;

  buf = (const int *) ptr;

  for (i = 0; i < len / sizeof(int); ++i)
  {
    if (buf[i] != (int) i)
      return -1;
  }

  return 0;
}


static enum MHD_Result
ahc_cont (void *cls,
          struct MHD_Connection *connection,
          const char *url,
          const char *method,
          const char *version,
          const char *upload_data, size_t *upload_data_size,
          void **req_cls)
{
  static int ptr;
  struct MHD_Response *response;
  enum MHD_Result ret;
  int *data;
  struct MHD_IoVec iov[TESTSTR_IOVCNT];
  int i;
  (void) cls;
  (void) url; (void) version;                      /* Unused. Silent compiler warning. */
  (void) upload_data; (void) upload_data_size;     /* Unused. Silent compiler warning. */

  if (0 != strcmp (MHD_HTTP_METHOD_GET, method))
    return MHD_NO;              /* unexpected method */
  if (&ptr != *req_cls)
  {
    *req_cls = &ptr;
    return MHD_YES;
  }
  *req_cls = NULL;

  /* Create some test data. */
  if (NULL == (data = (int *) malloc (TESTSTR_SIZE)))
    return MHD_NO;

  for (i = 0; i < (int) (TESTSTR_SIZE / sizeof(int)); ++i)
  {
    data[i] = i;
  }

  for (i = 0; i < TESTSTR_IOVCNT; ++i)
  {
    iov[i].iov_base = data + (((size_t) i)
                              * (TESTSTR_SIZE / TESTSTR_IOVCNT / sizeof(int)));
    iov[i].iov_len = TESTSTR_SIZE / TESTSTR_IOVCNT;
  }

  response = MHD_create_response_from_iovec (iov,
                                             TESTSTR_IOVCNT,
                                             &iov_free_callback,
                                             data);
  setup_response (response);
  ret = MHD_queue_response (connection, MHD_HTTP_OK, response);
  MHD_destroy_response (response);
  if (ret == MHD_NO)
    abort ();
  return ret;
}


/**
 * Create the response from non-contiguous buffers.
 * @return the response, aborts on error
 */
static struct MHD_Response *
make_ncont_response (void)
{
  struct MHD_Response *response;
  struct MHD_IoVec iov[TESTSTR_IOVCNT];
  struct iovncont_data *clear_cls;
  int i, j;

  clear_cls = (struct iovncont_data *) malloc (sizeof(struct iovncont_data));
  if (NULL == clear_cls)
    abort ();
  memset (iov, 0, sizeof(struct MHD_IoVec) * TESTSTR_IOVCNT);

  /* Create some test data. */
  for (j = TESTSTR_IOVCNT - 1; j >= 0; --j)
  {
    int *data;
    data = (int *) malloc (TESTSTR_IOVLEN);
    if (NULL == data)
      abort ();
    clear_cls->ptrs[j] = (void *) data;

    for (i = 0; i < (int) (TESTSTR_IOVLEN / sizeof(int)); ++i)
    {
      data[i] = i + (j * (int) (TESTSTR_IOVLEN / sizeof(int)));
    }
    iov[j].iov_base = (const void *) data;
    iov[j].iov_len = TESTSTR_IOVLEN;

  }

  response = MHD_create_response_from_iovec (iov,
                                             TESTSTR_IOVCNT,
                                             &iovncont_free_callback,
                                             clear_cls);
  setup_response (response);
  return response;
}


static enum MHD_Result
ahc_ncont (void *cls,
           struct MHD_Connection *connection,
           const char *url,
           const char *method,
           const char *version,
           const char *upload_data, size_t *upload_data_size,
           void **req_cls)
{
  static int ptr;
  struct MHD_Response *response;
  enum MHD_Result ret;
  (void) cls;
  (void) url; (void) version;                      /* Unused. Silent compiler warning. */
  (void) upload_data; (void) upload_data_size;     /* Unused. Silent compiler warning. */

  if (0 != strcmp (MHD_HTTP_METHOD_GET, method))
    return MHD_NO;              /* unexpected method */
  if (&ptr != *req_cls)
  {
    *req_cls = &ptr;
    return MHD_YES;
  }
  *req_cls = NULL;

  response = make_ncont_response ();
  ret = MHD_queue_response (connection,
                            MHD_HTTP_OK,
                            response);
  MHD_destroy_response (response);
  if (ret == MHD_NO)
    abort ();
  return ret;
}


static enum MHD_Result
ahc_shared (void *cls,
            struct MHD_Connection *connection,
            const char *url,
            const char *method,
            const char *version,
            const char *upload_data, size_t *upload_data_size,
            void **req_cls)
{
  static int ptr;
  (void) cls;
  (void) url; (void) version;                      /* Unused. Silent compiler warning. */
  (void) upload_data; (void) upload_data_size;     /* Unused. Silent compiler warning. */

  if (0 != strcmp (MHD_HTTP_METHOD_GET, method))
    return MHD_NO;              /* unexpected method */
  if (&ptr != *req_cls)
  {
    *req_cls = &ptr;
    return MHD_YES;
  }
  *req_cls = NULL;

  if (MHD_NO == MHD_queue_response (connection, MHD_HTTP_OK, shared_response))
    abort ();
  return MHD_YES;
}


static enum MHD_Result
ahc_many (void *cls,
          struct MHD_Connection *connection,
          const char *url,
          const char *method,
          const char *version,
          const char *upload_data, size_t *upload_data_size,
          void **req_cls)
{
  static int ptr;
  struct MHD_Response *response;
  struct MHD_IoVec *iov;
  enum MHD_Result ret;
  unsigned int i;
  (void) cls;
  (void) url; (void) version;                      /* Unused. Silent compiler warning. */
  (void) upload_data; (void) upload_data_size;     /* Unused. Silent compiler warning. */

  if (0 != strcmp (MHD_HTTP_METHOD_GET, method))
    return MHD_NO;              /* unexpected method */
  if (&ptr != *req_cls)
  {
    *req_cls = &ptr;
    return MHD_YES;
  }
  *req_cls = NULL;

  iov = (struct MHD_IoVec *) malloc ((size_t) MANY_IOVCNT
                                     * sizeof(struct MHD_IoVec));
  if (NULL == iov)
    abort ();
  for (i = 0; i < MANY_IOVCNT; ++i)
  {
    iov[i].iov_base = many_elem;
    iov[i].iov_len = MANY_ELEM_LEN;
  }
  response = MHD_create_response_from_iovec (iov, MANY_IOVCNT, NULL, NULL);
  free (iov);
  setup_response (response);
  ret = MHD_queue_response (connection, MHD_HTTP_OK, response);
  MHD_destroy_response (response);
  if (ret == MHD_NO)
    abort ();
  return ret;
}


static unsigned int
testInternalGet (bool contiguous)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1600;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  init_cbc (&cbc);

  if (contiguous)
  {
    d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                          port, NULL, NULL, &ahc_cont, NULL, MHD_OPTION_END);
  }
  else
  {
    d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                          port, NULL, NULL, &ahc_ncont, NULL, MHD_OPTION_END);
  }

  if (d == NULL)
    return 1;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  if (oneone)
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
  else
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_0);
  /* NOTE: use of CONNECTTIMEOUT without also
     setting NOSIGNAL results in really weird
     crashes on my system!*/
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed: `%s'\n",
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 2;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 4;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 8;
  return check_headers (&cbc);
}


static unsigned int
testMultithreadedGet (void)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1601;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  init_cbc (&cbc);
  d = MHD_start_daemon (MHD_USE_THREAD_PER_CONNECTION
                        | MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG
                        | MHD_USE_AUTO,
                        port, NULL, NULL, &ahc_cont, NULL, MHD_OPTION_END);
  if (d == NULL)
    return 16;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  if (oneone)
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
  else
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_0);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  /* NOTE: use of CONNECTTIMEOUT without also
     setting NOSIGNAL results in really weird
     crashes on my system! */
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed: `%s'\n",
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 32;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 64;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 128;
  return check_headers (&cbc);
}


static unsigned int
testMultithreadedPoolGet (void)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1602;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  init_cbc (&cbc);
  d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG
                        | MHD_USE_AUTO,
                        port, NULL, NULL, &ahc_cont, NULL,
                        MHD_OPTION_THREAD_POOL_SIZE, MHD_CPU_COUNT,
                        MHD_OPTION_END);
  if (d == NULL)
    return 16;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  if (oneone)
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
  else
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_0);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  /* NOTE: use of CONNECTTIMEOUT without also
     setting NOSIGNAL results in really weird
     crashes on my system!*/
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed: `%s'\n",
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 32;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 64;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 128;
  return check_headers (&cbc);
}


static unsigned int
testExternalGet (int thread_unsafe)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLM *multi;
  CURLMcode mret;
  fd_set rs;
  fd_set ws;
  fd_set es;
  MHD_socket maxsock;
#ifdef MHD_WINSOCK_SOCKETS
  int maxposixs; /* Max socket number unused on W32 */
#else  /* MHD_POSIX_SOCKETS */
#define maxposixs maxsock
#endif /* MHD_POSIX_SOCKETS */
  int running;
  struct CURLMsg *msg;
  time_t start;
  struct timeval tv;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1603;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  multi = NULL;
  init_cbc (&cbc);
  d = MHD_start_daemon (MHD_USE_ERROR_LOG
                        | (thread_unsafe ? MHD_USE_NO_THREAD_SAFETY : 0),
                        port, NULL, NULL, &ahc_cont, NULL,
                        MHD_OPTION_APP_FD_SETSIZE, (int) FD_SETSIZE,
                        MHD_OPTION_END);
  if (d == NULL)
    return 256;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  if (oneone)
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
  else
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_0);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  /* NOTE: use of CONNECTTIMEOUT without also
     setting NOSIGNAL results in really weird
     crashes on my system! */
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");


  multi = curl_multi_init ();
  if (multi == NULL)
  {
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 512;
  }
  mret = curl_multi_add_handle (multi, c);
  if (mret != CURLM_OK)
  {
    curl_multi_cleanup (multi);
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 1024;
  }
  start = time (NULL);
  while ((time (NULL) - start < (time_t) MHD_TEST_TIMEOUTS_VAL) &&
         (multi != NULL))
  {
    maxsock = MHD_INVALID_SOCKET;
    maxposixs = -1;
    FD_ZERO (&rs);
    FD_ZERO (&ws);
    FD_ZERO (&es);
    curl_multi_perform (multi, &running);
    mret = curl_multi_fdset (multi, &rs, &ws, &es, &maxposixs);
    if (mret != CURLM_OK)
    {
      curl_multi_remove_handle (multi, c);
      curl_multi_cleanup (multi);
      curl_easy_cleanup (c);
      MHD_stop_daemon (d);
      return 2048;
    }
    if (MHD_YES != MHD_get_fdset (d, &rs, &ws, &es, &maxsock))
    {
      curl_multi_remove_handle (multi, c);
      curl_multi_cleanup (multi);
      curl_easy_cleanup (c);
      MHD_stop_daemon (d);
      return 4096;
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
    curl_multi_perform (multi, &running);
    if (0 == running)
    {
      int pending;
      int curl_fine = 0;
      while (NULL != (msg = curl_multi_info_read (multi, &pending)))
      {
        if (msg->msg == CURLMSG_DONE)
        {
          if (msg->data.result == CURLE_OK)
            curl_fine = 1;
          else
          {
            fprintf (stderr,
                     "%s failed at %s:%d: `%s'\n",
                     "curl_multi_perform",
                     __FILE__,
                     __LINE__, curl_easy_strerror (msg->data.result));
            abort ();
          }
        }
      }
      if (! curl_fine)
      {
        fprintf (stderr, "libcurl haven't returned OK code\n");
        abort ();
      }
      curl_multi_remove_handle (multi, c);
      curl_multi_cleanup (multi);
      curl_easy_cleanup (c);
      c = NULL;
      multi = NULL;
    }
    MHD_run (d);
  }
  if (NULL != multi)
  {
    /* The transfer has not finished in time: the reply is incomplete even if
       all the data has been received (a chunked message ends only with
       the empty line after the trailer section, RFC 9112, Section 7.1) */
    curl_multi_remove_handle (multi, c);
    curl_easy_cleanup (c);
    curl_multi_cleanup (multi);
    MHD_stop_daemon (d);
    fprintf (stderr, "The request has not been completed in time.\n");
    return 33554432;
  }
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 8192;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 16384;
  return check_headers (&cbc);
}


static unsigned int
testUnknownPortGet (void)
{
  struct MHD_Daemon *d;
  const union MHD_DaemonInfo *di;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;
  char buf[2048];

  struct sockaddr_in addr;
  socklen_t addr_len = sizeof(addr);
  memset (&addr, 0, sizeof(addr));
  addr.sin_family = AF_INET;
  addr.sin_port = 0;
  addr.sin_addr.s_addr = INADDR_ANY;

  init_cbc (&cbc);
  d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                        0, NULL, NULL, &ahc_cont, NULL,
                        MHD_OPTION_SOCK_ADDR, &addr,
                        MHD_OPTION_END);
  if (d == NULL)
    return 32768;

  if (MHD_NO == MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
  {
    di = MHD_get_daemon_info (d, MHD_DAEMON_INFO_LISTEN_FD);
    if (di == NULL)
      return 65536;

    if (0 != getsockname (di->listen_fd, (struct sockaddr *) &addr, &addr_len))
      return 131072;

    if (addr.sin_family != AF_INET)
      return 26214;
    port = ntohs (addr.sin_port);
  }
  else
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }

  snprintf (buf, sizeof(buf), "http://127.0.0.1:%u/",
            (unsigned int) port);

  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, buf);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  if (oneone)
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_1);
  else
    curl_easy_setopt (c, CURLOPT_HTTP_VERSION, (long) CURL_HTTP_VERSION_1_0);
  /* NOTE: use of CONNECTTIMEOUT without also
     setting NOSIGNAL results in really weird
     crashes on my system! */
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed: `%s'\n",
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 524288;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 1048576;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 2097152;
  return check_headers (&cbc);
}


/**
 * Check that a small connection memory pool does not limit the size of
 * the reply: get a reply much larger than the pool.
 */
static unsigned int
testSmallPoolGet (void)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1604;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  init_cbc (&cbc);
  d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                        port, NULL, NULL, &ahc_ncont, NULL,
                        MHD_OPTION_CONNECTION_MEMORY_LIMIT,
                        (size_t) SMALL_POOL_SIZE,
                        MHD_OPTION_END);
  if (d == NULL)
    return 8388608;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_HTTP_VERSION,
                    (long) (oneone ?
                            CURL_HTTP_VERSION_1_1 : CURL_HTTP_VERSION_1_0));
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed with the small pool: `%s'\n",
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 8388608;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (cbc.pos != TESTSTR_SIZE)
    return 8388608;
  if (0 != check_read_data (cbc.buf, cbc.pos))
    return 8388608;
  return check_headers (&cbc);
}


/**
 * Get several replies with the same response object.
 */
static unsigned int
testSharedGet (void)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  CURLcode errornum;
  uint16_t port;
  unsigned int i;
  unsigned int result = 0;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1605;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  ncont_freed = 0;
  shared_response = make_ncont_response ();
  d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG,
                        port, NULL, NULL, &ahc_shared, NULL, MHD_OPTION_END);
  if (d == NULL)
  {
    MHD_destroy_response (shared_response);
    return 16777216;
  }
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d);
      MHD_destroy_response (shared_response);
      return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &copyBuffer);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_HTTP_VERSION,
                    (long) (oneone ?
                            CURL_HTTP_VERSION_1_1 : CURL_HTTP_VERSION_1_0));
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  for (i = 0; (0 == result) && (i < SHARED_REPLIES); ++i)
  {
    init_cbc (&cbc);
    if (CURLE_OK != (errornum = curl_easy_perform (c)))
    {
      fprintf (stderr,
               "curl_easy_perform failed: `%s'\n",
               curl_easy_strerror (errornum));
      result = 16777216;
    }
    else if ((cbc.pos != TESTSTR_SIZE) ||
             (0 != check_read_data (cbc.buf, cbc.pos)))
    {
      fprintf (stderr, "Wrong data in the reply %u\n", i + 1);
      result = 16777216;
    }
    else
      result = check_headers (&cbc);
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (0 != ncont_freed)
  {
    fprintf (stderr, "The response data was freed while still in use\n");
    result = 16777216;
  }
  MHD_destroy_response (shared_response);
  shared_response = NULL;
  if ((0 == result) && (1 != ncont_freed))
  {
    fprintf (stderr, "Expected one cleanup of the response data, got %u\n",
             ncont_freed);
    result = 16777216;
  }
  return result;
}


/**
 * Get the reply with many elements pointing to the same memory.
 * @param poll_flag the polling function: zero for select(), #MHD_USE_POLL
 *                  or #MHD_USE_EPOLL
 */
static unsigned int
testManyElementsGet (unsigned int poll_flag)
{
  struct MHD_Daemon *d;
  CURL *c;
  struct CBC cbc;
  struct ManyCheck mc;
  CURLcode errornum;
  uint16_t port;

  if (MHD_NO != MHD_is_feature_supported (MHD_FEATURE_AUTODETECT_BIND_PORT))
    port = 0;
  else
  {
    port = 1606;
    if (oneone)
      port += 10;
    if (use_chunked)
      port += 50;
  }

  init_cbc (&cbc);
  mc.pos = 0;
  mc.bad = 0;
  d = MHD_start_daemon (MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG
                        | poll_flag,
                        port, NULL, NULL, &ahc_many, NULL,
                        MHD_OPTION_CONNECTION_MEMORY_LIMIT,
                        (size_t) MANY_POOL_SIZE,
                        MHD_OPTION_END);
  if (d == NULL)
    return 33554432;
  if (0 == port)
  {
    const union MHD_DaemonInfo *dinfo;
    dinfo = MHD_get_daemon_info (d, MHD_DAEMON_INFO_BIND_PORT);
    if ((NULL == dinfo) || (0 == dinfo->port) )
    {
      MHD_stop_daemon (d); return 32;
    }
    port = dinfo->port;
  }
  c = curl_easy_init ();
  curl_easy_setopt (c, CURLOPT_URL, "http://127.0.0.1/");
  curl_easy_setopt (c, CURLOPT_PORT, (long) port);
  curl_easy_setopt (c, CURLOPT_WRITEFUNCTION, &check_many_data);
  curl_easy_setopt (c, CURLOPT_WRITEDATA, &mc);
  curl_easy_setopt (c, CURLOPT_HEADERFUNCTION, &check_header);
  curl_easy_setopt (c, CURLOPT_HEADERDATA, &cbc);
  curl_easy_setopt (c, CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt (c, CURLOPT_TIMEOUT, (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_CONNECTTIMEOUT,
                    (long) MHD_TEST_TIMEOUTS_VAL);
  curl_easy_setopt (c, CURLOPT_HTTP_VERSION,
                    (long) (oneone ?
                            CURL_HTTP_VERSION_1_1 : CURL_HTTP_VERSION_1_0));
  curl_easy_setopt (c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt (c, CURLOPT_PROXY, "");
  if (CURLE_OK != (errornum = curl_easy_perform (c)))
  {
    fprintf (stderr,
             "curl_easy_perform failed with many elements (%s): `%s'\n",
             (MHD_USE_EPOLL == poll_flag) ? "epoll" :
             ((MHD_USE_POLL == poll_flag) ? "poll" : "select"),
             curl_easy_strerror (errornum));
    curl_easy_cleanup (c);
    MHD_stop_daemon (d);
    return 33554432;
  }
  curl_easy_cleanup (c);
  MHD_stop_daemon (d);
  if (MANY_SIZE != mc.pos)
  {
    fprintf (stderr, "Expected %lu bytes of the reply with many elements, "
             "got %lu\n", (unsigned long) MANY_SIZE, (unsigned long) mc.pos);
    return 33554432;
  }
  if (mc.bad)
  {
    fprintf (stderr, "Wrong data in the reply with many elements\n");
    return 33554432;
  }
  return check_headers_n (&cbc, MANY_SIZE);
}


int
main (int argc, char *const *argv)
{
  unsigned int errorCount = 0;
  (void) argc;   /* Unused. Silent compiler warning. */

  if ((NULL == argv) || (NULL == argv[0]))
    return 99;
  oneone = has_in_name (argv[0], "11");
  use_chunked = has_in_name (argv[0], "_chunked");

  if (0 != curl_global_init (CURL_GLOBAL_WIN32))
    return 2;
  if (MHD_YES == MHD_is_feature_supported (MHD_FEATURE_THREADS))
  {
    errorCount += testInternalGet (true);
    errorCount += testInternalGet (false);
    errorCount += testMultithreadedGet ();
    errorCount += testMultithreadedPoolGet ();
    errorCount += testUnknownPortGet ();
    errorCount += testExternalGet (0);
    errorCount += testSmallPoolGet ();
    errorCount += testSharedGet ();
    errorCount += testManyElementsGet (0);
    if (MHD_YES == MHD_is_feature_supported (MHD_FEATURE_POLL))
      errorCount += testManyElementsGet (MHD_USE_POLL);
    if (MHD_YES == MHD_is_feature_supported (MHD_FEATURE_EPOLL))
      errorCount += testManyElementsGet (MHD_USE_EPOLL);
  }
  errorCount += testExternalGet (! 0);
  if (errorCount != 0)
    fprintf (stderr, "Error (code: %u)\n", errorCount);
  curl_global_cleanup ();
  return (0 == errorCount) ? 0 : 1;       /* 0 == pass */
}
