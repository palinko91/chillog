#pragma once
/* Host stub of the FreeRTOS queue subset used by production (chart handoff
 * result/request mailboxes, recorder command/completion slots). Bounded
 * FIFO with pthread mutex+cond; blocking receives wait, zero-timeout calls
 * never block. Deterministic enough for ownership/interleaving tests;
 * timing behavior itself is device-verified, never claimed here.
 *
 * WF17: NULL queue handles ABORT, mirroring target FreeRTOS
 * `configASSERT(pxQueue)` (on device the assert fires before any NULL
 * dereference and the abort reboots the board). The previous silent
 * `pdFALSE`-on-NULL masked the empty-storage boot loop in which the UI
 * tick polled a never-created result queue; every production call site
 * must therefore NULL-guard before touching a queue. xQueueCreate keeps
 * the genuine FreeRTOS contract (NULL only on allocation failure). */
#include "freertos/FreeRTOS.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

typedef struct {
  pthread_mutex_t mu;
  pthread_cond_t cond;
  unsigned char *buf;
  size_t item_size;
  int len, head, tail, count;
} chillog_host_queue_t;
typedef chillog_host_queue_t *QueueHandle_t;

/* WF17: mirror target FreeRTOS `configASSERT(pxQueue)` — a NULL handle is a
 * firmware bug (on device: abort + reboot loop), never an "empty queue".
 * Every production call site NULL-guards first; the stub enforces it. */
static inline void chillog_host_assert_queue(QueueHandle_t q, const char *fn) {
  if (!q) {
    fprintf(stderr, "host-queue: NULL handle in %s (target would abort)\n",
            fn);
    abort();
  }
}

static inline QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item) {
  chillog_host_queue_t *q =
      (chillog_host_queue_t *)malloc(sizeof(chillog_host_queue_t));
  if (!q || len == 0 || item == 0) {
    free(q);
    return NULL;
  }
  q->buf = (unsigned char *)malloc(len * item);
  if (!q->buf) {
    free(q);
    return NULL;
  }
  pthread_mutex_init(&q->mu, NULL);
  pthread_cond_init(&q->cond, NULL);
  q->item_size = item;
  q->len = (int)len;
  q->head = q->tail = q->count = 0;
  return q;
}

static inline BaseType_t xQueueSend(QueueHandle_t q, const void *item,
                                    TickType_t wait) {
  (void)wait;
  chillog_host_assert_queue(q, "xQueueSend");
  if (!item)
    return pdFALSE;
  pthread_mutex_lock(&q->mu);
  if (q->count >= q->len) {
    pthread_mutex_unlock(&q->mu);
    return pdFALSE;
  }
  memcpy(q->buf + (size_t)q->tail * q->item_size, item, q->item_size);
  q->tail = (q->tail + 1) % q->len;
  q->count++;
  pthread_cond_signal(&q->cond);
  pthread_mutex_unlock(&q->mu);
  return pdTRUE;
}

static inline BaseType_t xQueueSendToFront(QueueHandle_t q, const void *item,
                                           TickType_t wait) {
  (void)wait;
  chillog_host_assert_queue(q, "xQueueSendToFront");
  if (!item)
    return pdFALSE;
  pthread_mutex_lock(&q->mu);
  if (q->count >= q->len) {
    pthread_mutex_unlock(&q->mu);
    return pdFALSE;
  }
  q->head = (q->head - 1 + q->len) % q->len;
  memcpy(q->buf + (size_t)q->head * q->item_size, item, q->item_size);
  q->count++;
  pthread_cond_signal(&q->cond);
  pthread_mutex_unlock(&q->mu);
  return pdTRUE;
}

static inline BaseType_t xQueueReceive(QueueHandle_t q, void *item,
                                       TickType_t wait) {
  chillog_host_assert_queue(q, "xQueueReceive");
  if (!item)
    return pdFALSE;
  pthread_mutex_lock(&q->mu);
  while (q->count == 0) {
    if (wait == 0) {
      pthread_mutex_unlock(&q->mu);
      return pdFALSE;
    }
    pthread_cond_wait(&q->cond, &q->mu);
  }
  memcpy(item, q->buf + (size_t)q->head * q->item_size, q->item_size);
  q->head = (q->head + 1) % q->len;
  q->count--;
  pthread_mutex_unlock(&q->mu);
  return pdTRUE;
}
