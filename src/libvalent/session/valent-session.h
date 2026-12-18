// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: Andy Holmes <andrew.g.r.holmes@gmail.com>

#pragma once

#if !defined (VALENT_INSIDE) && !defined (VALENT_COMPILATION)
# error "Only <valent.h> can be included directly."
#endif

#include "../core/valent-component.h"

G_BEGIN_DECLS

#define VALENT_TYPE_SESSION (valent_session_get_type ())

VALENT_AVAILABLE_IN_1_0
G_DECLARE_FINAL_TYPE (ValentSession, valent_session, VALENT, SESSION, ValentComponent)

VALENT_AVAILABLE_IN_1_0
ValentSession * valent_session_get_default (void);

VALENT_AVAILABLE_IN_1_0
gboolean        valent_session_get_active    (ValentSession *session);
VALENT_AVAILABLE_IN_1_0
gboolean        valent_session_get_inhibited (ValentSession *session);
VALENT_AVAILABLE_IN_1_0
gboolean        valent_session_get_locked    (ValentSession *session);
VALENT_AVAILABLE_IN_1_0
void            valent_session_set_locked    (ValentSession *session,
                                              gboolean       state);
VALENT_AVAILABLE_IN_1_0
void            valent_session_inhibit       (ValentSession *session,
                                              const char    *reason);
VALENT_AVAILABLE_IN_1_0
void            valent_session_uninhibit     (ValentSession *session);

G_END_DECLS

