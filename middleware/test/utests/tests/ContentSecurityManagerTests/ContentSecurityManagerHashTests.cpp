#include <gtest/gtest.h>

#include "ContentSecurityManager.h"

int main(int argc, char** argv)
{
	testing::InitGoogleTest(&argc, argv);
	return RUN_ALL_TESTS();
}

namespace
{

const char* moneyTraceMetadata[][2] = {{"traceType", "trace-id"}};
const char* accessAttributes[][2] = {{"attribute", "value"}};
const char contentMetadata[] = "content-metadata";
const char licenseRequest[] = "license-request";
const char keySystemId[] = "widevine";
const char mediaUsage[] = "stream";
const char accessToken[] = "access-token";

class TestContentSecurityManager : public ContentSecurityManager
{
public:
	bool UpdateSessionState(int64_t, bool) override
	{
		++sessionStateUpdates;
		return reactivateSession;
	}

	int backendCalls = 0;
	int sessionStateUpdates = 0;
	bool reactivateSession = true;
	std::size_t receivedHash = 0;

protected:
	bool AcquireLicenseOpenOrUpdate(std::string, std::string, const char*,
			const char*[][2], const char*[][2], const char*, size_t,
			const char*, size_t, const char*, const char*, const char*, size_t,
			ContentSecurityManagerSession& session, std::size_t inputSummaryHash,
			char**, size_t*, int32_t*, int32_t*, int32_t*, bool, int) override
	{
		++backendCalls;
		receivedHash = inputSummaryHash;
		session = ContentSecurityManagerSession(100 + backendCalls, inputSummaryHash);
		return true;
	}
};

std::size_t ExpectedInputHash()
{
	return ContentSecurityManager::getInputSummaryHash(moneyTraceMetadata, contentMetadata,
			sizeof(contentMetadata) - 1, licenseRequest, keySystemId,
			mediaUsage, accessToken, false);
}

bool Acquire(TestContentSecurityManager& manager, ContentSecurityManagerSession& session)
{
	char* licenseResponse = nullptr;
	size_t licenseResponseLength = 0;
	int32_t statusCode = 0;
	int32_t reasonCode = 0;
	int32_t businessStatus = 0;

	return manager.AcquireLicense("client", "app", "license-url", moneyTraceMetadata,
			accessAttributes, contentMetadata, sizeof(contentMetadata) - 1,
			licenseRequest, sizeof(licenseRequest) - 1, keySystemId,
			mediaUsage, accessToken, sizeof(accessToken) - 1,
			session, &licenseResponse, &licenseResponseLength,
			&statusCode, &reasonCode, &businessStatus, false, 0);
}

TEST(ContentSecurityManagerHashTests, SuccessfulOpenUsesTheHashComputedByAcquireLicense)
{
	TestContentSecurityManager manager;
	ContentSecurityManagerSession session;

	ASSERT_TRUE(Acquire(manager, session));
	EXPECT_EQ(manager.backendCalls, 1);
	EXPECT_EQ(manager.receivedHash, ExpectedInputHash());
	EXPECT_EQ(session.getInputSummaryHash(), manager.receivedHash);
}

TEST(ContentSecurityManagerHashTests, SuccessfulUpdateUsesTheHashComputedByAcquireLicense)
{
	TestContentSecurityManager manager;
	ContentSecurityManagerSession session(200, ExpectedInputHash() ^ 1);

	manager.reactivateSession = false;
	ASSERT_TRUE(Acquire(manager, session));
	EXPECT_EQ(manager.backendCalls, 1);
	EXPECT_EQ(manager.receivedHash, ExpectedInputHash());
	EXPECT_EQ(session.getInputSummaryHash(), manager.receivedHash);
}

TEST(ContentSecurityManagerHashTests, MatchingSessionStillUsesTheReactivationPath)
{
	TestContentSecurityManager manager;
	ContentSecurityManagerSession session(300, ExpectedInputHash());

	ASSERT_TRUE(Acquire(manager, session));
	EXPECT_EQ(manager.sessionStateUpdates, 1);
	EXPECT_EQ(manager.backendCalls, 0);
}

}
