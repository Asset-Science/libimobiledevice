/*
 * pairing_lock.c
 * Serialises pairing per device inside one process (DESK-5337).
 *
 * Copyright (c) 2026 Asset Science. All Rights Reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * Why: lockdownd_client_new_with_handshake pairs on its own when it reads "no pair record".
 * Two threads opening a handshake to one unpaired phone at once both read "absent", both
 * generate a host key pair, both send Pair and both save a record. The phone keeps one
 * pairing and the record store keeps the other, and every later handshake fails with
 * LOCKDOWN_E_SSL_ERROR until the phone is replugged. Holding this lock from the record read
 * to the save makes the second thread read the first thread's record instead.
 *
 * One mutex and one condition variable guard a list of devices. Entries are never freed (one
 * small entry per device seen by the process), so a waiter never holds a dangling entry.
 */

#ifdef HAVE_CONFIG_H
#include <config.h>
#endif

#include <stdlib.h>
#include <string.h>

#include "pairing_lock.h"

#ifdef _WIN32
#include <windows.h>
typedef DWORD pl_thread_t;
#define PL_SELF() GetCurrentThreadId()
#define PL_SAME(a, b) ((a) == (b))
static SRWLOCK pl_mutex = SRWLOCK_INIT;
static CONDITION_VARIABLE pl_cond = CONDITION_VARIABLE_INIT;
#define PL_LOCK() AcquireSRWLockExclusive(&pl_mutex)
#define PL_UNLOCK() ReleaseSRWLockExclusive(&pl_mutex)
#define PL_WAKE_ALL() WakeAllConditionVariable(&pl_cond)
static unsigned long long pl_now_ms(void)
{
	return (unsigned long long)GetTickCount64();
}
static void pl_wait(unsigned int ms)
{
	/* Re-acquires pl_mutex before returning, on success and on timeout alike. */
	SleepConditionVariableSRW(&pl_cond, &pl_mutex, ms, 0);
}
#else
#include <pthread.h>
#include <time.h>
#include <sys/time.h>
typedef pthread_t pl_thread_t;
#define PL_SELF() pthread_self()
#define PL_SAME(a, b) pthread_equal((a), (b))
static pthread_mutex_t pl_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pl_cond = PTHREAD_COND_INITIALIZER;
#define PL_LOCK() pthread_mutex_lock(&pl_mutex)
#define PL_UNLOCK() pthread_mutex_unlock(&pl_mutex)
#define PL_WAKE_ALL() pthread_cond_broadcast(&pl_cond)
static unsigned long long pl_now_ms(void)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	return (unsigned long long)tv.tv_sec * 1000ULL + (unsigned long long)(tv.tv_usec / 1000);
}
static void pl_wait(unsigned int ms)
{
	struct timeval now;
	struct timespec ts;
	gettimeofday(&now, NULL);
	ts.tv_sec = now.tv_sec + ms / 1000;
	ts.tv_nsec = now.tv_usec * 1000 + 1000000L * (ms % 1000);
	ts.tv_sec += ts.tv_nsec / 1000000000L;
	ts.tv_nsec %= 1000000000L;
	pthread_cond_timedwait(&pl_cond, &pl_mutex, &ts);
}
#endif

struct pl_entry {
	char *udid;
	pl_thread_t owner;
	unsigned int depth; /* 0 = free */
	struct pl_entry *next;
};

static struct pl_entry *pl_entries = NULL;

/* Caller holds pl_mutex. */
static struct pl_entry *pl_find(const char *udid)
{
	struct pl_entry *e = pl_entries;
	while (e) {
		if (strcmp(e->udid, udid) == 0) {
			return e;
		}
		e = e->next;
	}
	return NULL;
}

int pairing_lock_acquire(const char *udid, unsigned int timeout_ms)
{
	struct pl_entry *e;
	pl_thread_t self = PL_SELF();
	unsigned long long deadline = pl_now_ms() + timeout_ms;

	if (!udid) {
		return 0;
	}

	PL_LOCK();
	e = pl_find(udid);
	if (!e) {
		size_t len = strlen(udid) + 1;
		e = (struct pl_entry *)calloc(1, sizeof(struct pl_entry));
		if (e) {
			e->udid = (char *)malloc(len);
			if (e->udid) {
				memcpy(e->udid, udid, len);
			}
		}
		if (!e || !e->udid) {
			if (e) {
				free(e);
			}
			PL_UNLOCK();
			return 0;
		}
		e->next = pl_entries;
		pl_entries = e;
	}

	if (e->depth > 0 && PL_SAME(e->owner, self)) {
		e->depth++;
		PL_UNLOCK();
		return 1;
	}

	while (e->depth > 0) {
		unsigned long long now = pl_now_ms();
		if (now >= deadline) {
			PL_UNLOCK();
			return 0;
		}
		pl_wait((unsigned int)(deadline - now));
	}

	e->owner = self;
	e->depth = 1;
	PL_UNLOCK();
	return 1;
}

void pairing_lock_release(const char *udid)
{
	struct pl_entry *e;

	if (!udid) {
		return;
	}

	PL_LOCK();
	e = pl_find(udid);
	if (e && e->depth > 0 && PL_SAME(e->owner, PL_SELF())) {
		e->depth--;
		if (e->depth == 0) {
			PL_WAKE_ALL();
		}
	}
	PL_UNLOCK();
}
