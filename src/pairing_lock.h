/*
 * pairing_lock.h
 * Serialises pairing per device inside one process (DESK-5337).
 *
 * Copyright (c) 2026 Asset Science. All Rights Reserved.
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 */

#ifndef __PAIRING_LOCK_H
#define __PAIRING_LOCK_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * How long a caller waits for another thread's pairing of the same device before it goes on
 * without the lock (the behaviour before DESK-5337). A Pair request answers within a few
 * seconds, even when the phone shows the Trust dialog (it returns
 * LOCKDOWN_E_PAIRING_DIALOG_RESPONSE_PENDING at once). A holder stuck in I/O can take longer:
 * the WiFiAddress read and the Pair exchange each have a 30 s receive timeout, so 65 s covers
 * the holder's worst case and the waiter still never waits for ever.
 */
#define PAIRING_LOCK_WAIT_MS 65000

/*
 * Take the pairing lock for udid. Re-entrant on the same thread: lockdownd_pair called from
 * inside a handshake that already holds it just counts up.
 * Returns 1 when the lock is held (call pairing_lock_release once for it), 0 when timeout_ms
 * passed with another thread still holding it, or udid is NULL, or memory ran out; the caller
 * then goes on unlocked and must NOT release.
 */
int pairing_lock_acquire(const char *udid, unsigned int timeout_ms);

/* Release one hold taken by pairing_lock_acquire on this thread. */
void pairing_lock_release(const char *udid);

#ifdef __cplusplus
}
#endif

#endif
