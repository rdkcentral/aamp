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

#ifndef AAMP_MOCK_INTERFACE_PLAYER_RDK_H
#define AAMP_MOCK_INTERFACE_PLAYER_RDK_H

#include <gmock/gmock.h>
#include <memory>

/**
 * @brief Optional mock for the FakeInterfacePlayerRDK; calls are forwarded when it is set.
 */
class MockInterfacePlayerRDK
{
public:
	MOCK_METHOD(void, ConfigurePipeline, (int videoFormat));
	MOCK_METHOD(void, Stop, (bool keepLastFrame));
	MOCK_METHOD(void, SetAudioVolume, (int volume));
};

extern std::shared_ptr<MockInterfacePlayerRDK> g_mockInterfacePlayerRDK;

#endif /* AAMP_MOCK_INTERFACE_PLAYER_RDK_H */
