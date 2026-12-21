/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2026 RDK Management
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "gstdrmearlycaps.h"

#include <gtest/gtest.h>
#include <vector>

namespace
{
std::vector<GstEventType> g_receivedEvents;
GstCaps *g_receivedCaps = nullptr;

gboolean RecordEvent(GstPad *, GstObject *, GstEvent *event)
{
	g_receivedEvents.push_back(GST_EVENT_TYPE(event));
	if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS)
	{
		GstCaps *caps = nullptr;
		gst_event_parse_caps(event, &caps);
		gst_caps_replace(&g_receivedCaps, caps);
	}
	gst_event_unref(event);
	return TRUE;
}

size_t CountReceived(GstEventType type)
{
	size_t count = 0;
	for (GstEventType received : g_receivedEvents)
	{
		if (received == type)
		{
			count++;
		}
	}
	return count;
}
} // namespace

class GstDrmEarlyCapsTests : public ::testing::Test
{
protected:
	GstPad *mSrcPad = nullptr;
	GstPad *mSinkPad = nullptr;
	GstCaps *mCaps = nullptr;

	static void SetUpTestSuite()
	{
		gst_init(nullptr, nullptr);
	}

	void SetUp() override
	{
		g_unsetenv(PLAYER_RIALTO_EARLY_CAPS_ENV);
		g_receivedEvents.clear();
		gst_caps_replace(&g_receivedCaps, nullptr);
		mSrcPad = gst_pad_new("src", GST_PAD_SRC);
		mSinkPad = gst_pad_new("sink", GST_PAD_SINK);
		gst_pad_set_event_function(mSinkPad, RecordEvent);
		gst_pad_set_active(mSrcPad, TRUE);
		gst_pad_set_active(mSinkPad, TRUE);
		mCaps = gst_caps_from_string("video/x-h265, alignment=(string)au, stream-format=(string)hvc1");
	}

	void TearDown() override
	{
		g_unsetenv(PLAYER_RIALTO_EARLY_CAPS_ENV);
		gst_pad_set_active(mSrcPad, FALSE);
		gst_pad_set_active(mSinkPad, FALSE);
		gst_object_unref(mSrcPad);
		gst_object_unref(mSinkPad);
		gst_caps_unref(mCaps);
		gst_caps_replace(&g_receivedCaps, nullptr);
	}

	void StorePendingCaps()
	{
		gst_pad_push_event(mSrcPad, gst_event_new_stream_start("early-caps-test"));
		gst_pad_push_event(mSrcPad, gst_event_new_caps(mCaps));
	}
};

TEST_F(GstDrmEarlyCapsTests, EnabledWhenUnset)
{
	EXPECT_TRUE(gst_drm_early_caps_enabled());
}

TEST_F(GstDrmEarlyCapsTests, EnabledForOneAndTrue)
{
	for (const char *value : {"1", "true", "TRUE", "True"})
	{
		g_setenv(PLAYER_RIALTO_EARLY_CAPS_ENV, value, TRUE);
		EXPECT_TRUE(gst_drm_early_caps_enabled()) << value;
	}
}

TEST_F(GstDrmEarlyCapsTests, DisabledForOtherValues)
{
	for (const char *value : {"0", "false", "", "yes", "11"})
	{
		g_setenv(PLAYER_RIALTO_EARLY_CAPS_ENV, value, TRUE);
		EXPECT_FALSE(gst_drm_early_caps_enabled()) << value;
	}
}

TEST_F(GstDrmEarlyCapsTests, NullPadIsNoOp)
{
	EXPECT_FALSE(gst_drm_push_pending_caps(nullptr));
}

TEST_F(GstDrmEarlyCapsTests, UnlinkedPadIsNoOp)
{
	StorePendingCaps();
	EXPECT_FALSE(gst_drm_push_pending_caps(mSrcPad));
	EXPECT_TRUE(g_receivedEvents.empty());
}

TEST_F(GstDrmEarlyCapsTests, LinkedPadWithoutCapsIsNoOp)
{
	ASSERT_EQ(gst_pad_link(mSrcPad, mSinkPad), GST_PAD_LINK_OK);
	EXPECT_FALSE(gst_drm_push_pending_caps(mSrcPad));
	EXPECT_EQ(CountReceived(GST_EVENT_CAPS), 0u);
}

TEST_F(GstDrmEarlyCapsTests, PendingCapsStayPendingAfterLinkWithoutPush)
{
	StorePendingCaps();
	ASSERT_EQ(gst_pad_link(mSrcPad, mSinkPad), GST_PAD_LINK_OK);
	EXPECT_EQ(CountReceived(GST_EVENT_CAPS), 0u);
}

TEST_F(GstDrmEarlyCapsTests, PendingCapsDeliveredToLinkedPeer)
{
	StorePendingCaps();
	ASSERT_EQ(gst_pad_link(mSrcPad, mSinkPad), GST_PAD_LINK_OK);

	EXPECT_TRUE(gst_drm_push_pending_caps(mSrcPad));

	ASSERT_EQ(CountReceived(GST_EVENT_CAPS), 1u);
	ASSERT_NE(g_receivedCaps, nullptr);
	EXPECT_TRUE(gst_caps_is_equal(g_receivedCaps, mCaps));
	ASSERT_GE(g_receivedEvents.size(), 2u);
	EXPECT_EQ(g_receivedEvents[0], GST_EVENT_STREAM_START);
	EXPECT_EQ(g_receivedEvents[1], GST_EVENT_CAPS);
}

TEST_F(GstDrmEarlyCapsTests, DeliveredCapsAreNotSentAgain)
{
	StorePendingCaps();
	ASSERT_EQ(gst_pad_link(mSrcPad, mSinkPad), GST_PAD_LINK_OK);
	ASSERT_TRUE(gst_drm_push_pending_caps(mSrcPad));

	EXPECT_TRUE(gst_drm_push_pending_caps(mSrcPad));
	EXPECT_EQ(CountReceived(GST_EVENT_CAPS), 1u);
	EXPECT_EQ(CountReceived(GST_EVENT_STREAM_START), 1u);
}

TEST_F(GstDrmEarlyCapsTests, FlushingPadIsNotPushed)
{
	StorePendingCaps();
	ASSERT_EQ(gst_pad_link(mSrcPad, mSinkPad), GST_PAD_LINK_OK);
	gst_pad_set_active(mSrcPad, FALSE);

	EXPECT_FALSE(gst_drm_push_pending_caps(mSrcPad));
	EXPECT_EQ(CountReceived(GST_EVENT_CAPS), 0u);
}

int main(int argc, char **argv)
{
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}
