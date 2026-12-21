/*
* Copyright 2026 RDK Management
*
* This library is free software; you can redistribute it and/or
* modify it under the terms of the GNU Lesser General Public
* License as published by the Free Software Foundation, version 2.1
* of the license.
*
* This library is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
* Lesser General Public License for more details.
*
* You should have received a copy of the GNU Lesser General Public
* License along with this library; if not, write to the
* Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
* Boston, MA 02110-1301, USA.
*/

/**
 * @file gstdrmearlycaps.h
 * @brief Forwards a decryptor's pending caps downstream before the DRM
 *        session is created, so the sink can configure while the licence
 *        is fetched.
 */

#ifndef _GST_DRM_EARLY_CAPS_H_
#define _GST_DRM_EARLY_CAPS_H_

#include <gst/gst.h>

#define PLAYER_RIALTO_EARLY_CAPS_ENV "PLAYER_RIALTO_EARLY_CAPS"

/**
 * @brief Whether early caps forwarding is enabled.
 * @return true when unset, "1", or "true" (any case)
 */
bool gst_drm_early_caps_enabled();

/**
 * @brief Push the pad's sticky caps event (and any pending sticky events
 *        before it) to the linked peer.
 *
 * Must be called from the streaming thread. Does nothing when the pad is
 * not linked or has no caps; caps already delivered are not sent again.
 *
 * @param srcpad decryptor source pad
 * @return true if the caps event is now delivered to the peer
 */
bool gst_drm_push_pending_caps(GstPad *srcpad);

#endif /* _GST_DRM_EARLY_CAPS_H_ */
