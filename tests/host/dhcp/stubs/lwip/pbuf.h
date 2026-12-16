#pragma once
/* Mechanical pbuf stub: flat payload, real copy semantics, exact
 * accounting shared with lwip/mem.h. */
#include "lwip/arch.h"
#include "lwip/err.h"
#include "lwip/mem.h"
#include <string.h>

struct pbuf {
  struct pbuf *next;
  void *payload;
  u16_t len;
  u16_t tot_len;
  u8_t ref;
};

/* pbuf layer/type tags used by the pinned server (values pass through). */
#define PBUF_TRANSPORT 0
#define PBUF_IP 1
#define PBUF_LINK 2
#define PBUF_RAW 3
#define PBUF_RAM 0
#define PBUF_POOL 3

static inline struct pbuf *pbuf_alloc(u8_t layer, u16_t length, u8_t type) {
  (void)layer;
  (void)type;
  struct pbuf *p = (struct pbuf *)malloc(sizeof(*p));
  if (!p)
    return NULL;
  p->payload = malloc(length ? length : 1);
  if (!p->payload) {
    free(p);
    return NULL;
  }
  p->len = length;
  p->tot_len = length;
  p->ref = 1;
  p->next = NULL;
  test_mem_add((unsigned long)sizeof(*p) + length);
  return p;
}

static inline u8_t pbuf_free(struct pbuf *p) {
  if (!p)
    return 0;
  test_mem_sub((unsigned long)sizeof(*p) + p->tot_len);
  free(p->payload);
  free(p);
  return 0;
}

static inline u16_t pbuf_copy_partial(const struct pbuf *p, void *dataptr,
                                      u16_t len, u16_t offset) {
  if (!p || !dataptr || offset >= p->tot_len)
    return 0;
  if (offset + len > p->tot_len)
    len = (u16_t)(p->tot_len - offset);
  memcpy(dataptr, (const char *)p->payload + offset, len);
  return len;
}
