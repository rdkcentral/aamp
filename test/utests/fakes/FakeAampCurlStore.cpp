/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2022 RDK Management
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

#include "AampCurlStore.h"
#include "MockAampCurlStore.h"

std::shared_ptr<MockAampCurlStore> g_mockAampCurlStore{};

CurlStore::CurlStore(PrivateInstanceAAMP *pAamp)
{
}

CurlStore::~CurlStore()
{
}

void CurlStore::CurlInit(PrivateInstanceAAMP *pAamp, AampCurlInstance startIdx, unsigned int instanceCount, std::string proxyName, const std::string &RemoteHost)
{
}

void CurlStore::CurlTerm(PrivateInstanceAAMP *pAamp, AampCurlInstance startIdx, unsigned int instanceCount, bool isCloseFd,const std::string &RemoteHost )
{
	if (g_mockAampCurlStore != nullptr)
	{
		g_mockAampCurlStore->CurlTerm(pAamp, startIdx, instanceCount,
			isCloseFd, RemoteHost);
	}
}

CurlStore& CurlStore::GetCurlStoreInstance ( PrivateInstanceAAMP *pAamp )
{
	static CurlStore cs(pAamp);
	return cs;
}

int GetCurlResponseCode(CURL *curlhandle)
{
	int rv = 0;

	if (g_mockAampCurlStore != nullptr)
	{
		rv = g_mockAampCurlStore->GetCurlResponseCode(curlhandle);
	}

	return rv;
}

CURL* CurlStore::GetCurlHandle(PrivateInstanceAAMP *aamp,std::string url, AampCurlInstance startIdx )
{
    return nullptr;
}

void CurlStore::SaveCurlHandle (PrivateInstanceAAMP *aamp, std::string url, AampCurlInstance startIdx, CURL *curl )
{
}
