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

#ifndef AAMP_PLAYER_INSTANCE_AAMP_TEST_PEER_H
#define AAMP_PLAYER_INSTANCE_AAMP_TEST_PEER_H

#include "main_aamp.h"

/**
 * @brief Test access to non-public parts of PlayerInstanceAAMP.
 *
 * PlayerInstanceAAMP befriends this class. Add accessors only when a test needs them.
 */
class PlayerInstanceAAMPTestPeer
{
public:
	/**
	 * @brief The engine of the player, which is its PrivateInstanceAAMP base.
	 */
	static PrivateInstanceAAMP &Engine(PlayerInstanceAAMP &player)
	{
		return player;
	}

	/**
	 * @brief The session configuration of the player.
	 */
	static AampConfig &Config(PlayerInstanceAAMP &player)
	{
		return *player.mConfig;
	}

	/**
	 * @brief Mark the player as released, as its destructor does before the engine goes away.
	 */
	static void Release(PlayerInstanceAAMP &player)
	{
		std::lock_guard<std::mutex> lock(PlayerInstanceAAMP::mPrvAampMtx);
		player.mReleased = true;
	}
};

#endif /* AAMP_PLAYER_INSTANCE_AAMP_TEST_PEER_H */
