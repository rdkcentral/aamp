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

#include "FakePlayerCCManager.h"
#include "PlayerCCManager.h"

namespace
{
int gInvalidateHandleCount = 0;

class TestPlayerCCManager : public PlayerCCManagerBase
{
public:
	int GetId() override { return 0; }
	void Release(int) override {}
	void InvalidateHandle() override { ++gInvalidateHandleCount; }
	int SetStatus(bool) override { return 0; }
	int SetTrack(const std::string &, CCFormat) override { return 0; }
	int SetStyle(const std::string &) override { return 0; }
	void SetTrickplayStatus(bool) override {}
	void SetParentalControlStatus(bool) override {}
	bool IsOOBCCRenderingSupported() override { return false; }
	void StartRendering() override {}
	void StopRendering() override {}
	int SetDigitalChannel(unsigned int) override { return 0; }
	int SetAnalogChannel(unsigned int) override { return 0; }
	void ResetState() override {}
};
}

int PlayerCCManagerBase::SetStatus(bool) { return 0; }
int PlayerCCManagerBase::SetTrack(const std::string &, const CCFormat) { return 0; }
int PlayerCCManagerBase::SetStyle(const std::string &) { return 0; }
void PlayerCCManagerBase::SetTrickplayStatus(bool) {}
void PlayerCCManagerBase::SetParentalControlStatus(bool) {}
bool PlayerCCManagerBase::IsOOBCCRenderingSupported() { return false; }
void PlayerCCManagerBase::ResetState() {}

PlayerCCManagerBase *PlayerCCManager::GetInstance()
{
	static TestPlayerCCManager manager;
	return &manager;
}

namespace FakePlayerCCManager
{
void ResetInvalidateHandleCount()
{
	gInvalidateHandleCount = 0;
}

int GetInvalidateHandleCount()
{
	return gInvalidateHandleCount;
}
}
