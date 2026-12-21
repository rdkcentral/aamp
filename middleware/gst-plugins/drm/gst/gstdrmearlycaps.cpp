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
 * @file gstdrmearlycaps.cpp
 * @brief Early caps forwarding for the DRM decryptor plugins.
 */

#include "gstdrmearlycaps.h"

bool gst_drm_early_caps_enabled()
{
	const gchar *value = g_getenv(PLAYER_RIALTO_EARLY_CAPS_ENV);
	return !value || g_strcmp0(value, "1") == 0 || g_ascii_strcasecmp(value, "true") == 0;
}

bool gst_drm_push_pending_caps(GstPad *srcpad)
{
	if (srcpad == NULL || !gst_pad_is_linked(srcpad))
	{
		return false;
	}
	GstEvent *capsEvent = gst_pad_get_sticky_event(srcpad, GST_EVENT_CAPS, 0);
	if (capsEvent == NULL)
	{
		return false;
	}
	/* Re-pushing the stored event only sends sticky events the peer has not
	 * received yet, so delivered caps are not duplicated. */
	return gst_pad_push_event(srcpad, capsEvent) == TRUE;
}
