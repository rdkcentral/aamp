/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2025 RDK Management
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

#ifndef LICENSE_RESPONSE_UTILS_H
#define LICENSE_RESPONSE_UTILS_H

#include <cstddef>
#include <cstdlib>
#include <memory>

namespace ContentSecurityManagerUtils
{

using DecodedLicenseBuffer = std::unique_ptr<unsigned char, decltype(&std::free)>;

inline bool transferDecodedLicenseResponse(DecodedLicenseBuffer& decoded,
		size_t decodedLength, char** licenseResponse, size_t* licenseResponseLength)
{
	if (!decoded || decodedLength == 0)
	{
		decoded.reset();
		return false;
	}

	*licenseResponse = reinterpret_cast<char*>(decoded.release());
	*licenseResponseLength = decodedLength;
	return true;
}

}

#endif
