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

#ifndef AAMP_PRIVATE_INSTANCE_AAMP_TEST_PEER_H
#define AAMP_PRIVATE_INSTANCE_AAMP_TEST_PEER_H

#include <memory>
#include "priv_aamp.h"

/**
 * @brief Test access to non-public members of PrivateInstanceAAMP.
 *
 * PrivateInstanceAAMP befriends this class. Add accessors only when a test needs them.
 */
class PrivateInstanceAAMPTestPeer
{
public:
	/**
	 * @brief Create an instance that owns its session configuration.
	 * @param[in] config Session configuration, not null
	 */
	static std::unique_ptr<PrivateInstanceAAMP> CreateWithOwnedConfig(std::unique_ptr<AampConfig> config)
	{
		return std::unique_ptr<PrivateInstanceAAMP>(new PrivateInstanceAAMP(std::move(config)));
	}

	/**
	 * @brief Set the manifest downloader used by the engine (not owned).
	 */
	static void SetMPDDownloader(PrivateInstanceAAMP &aamp, AampMPDDownloader *downloader)
	{
		aamp.mMPDDownloaderInstance = downloader;
	}
};

#endif /* AAMP_PRIVATE_INSTANCE_AAMP_TEST_PEER_H */
