/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2020 RDK Management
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

#include <iostream>
#include <string>
#include <string.h>
#include <limits>

#include "MockAampGstPlayer.h"
#include "AampLogManager.h"
#include "MockAampUtils.h"

//include the google test dependencies
#include <gtest/gtest.h>
#include <gmock/gmock.h>

using ::testing::Return;
using ::testing::StrictMock;
using ::testing::_;

// unit under test
#include <AampConfig.cpp>
#ifndef UTEST
#error 	UTEST should be defined, so aamp.cfg & aampcfg.json can be created in the build folder & can be overwritten.
#endif

// Fakes to allow linkage
AampConfig *gpGlobalConfig{nullptr};

class AampConfigTests : public ::testing::Test
{
protected:
	std::unique_ptr<AampConfig> mAampConfig{};

	void SetUp() override
	{
		mAampConfig = std::unique_ptr<AampConfig>(new AampConfig());
		g_mockAampGstPlayer = std::make_shared<MockAAMPGstPlayer>(nullptr);
		g_mockAampUtils = std::make_shared<StrictMock<MockAampUtils>>();
		AampLogManager::lockLogLevel(false);
		AampLogManager::setLogLevel(eLOGLEVEL_WARN);
	}

	void TearDown() override
	{
		g_mockAampGstPlayer.reset();

		mAampConfig = nullptr;

		g_mockAampUtils.reset();
	}
};


const double minDouble = std::numeric_limits<double>::lowest();
const double maxDouble = std::numeric_limits<double>::max();

TEST_F(AampConfigTests, configStringToBool)
{
	EXPECT_TRUE(ConfigLookup::ConfigStringValueToBool("True"));
	EXPECT_TRUE(ConfigLookup::ConfigStringValueToBool("1"));
	EXPECT_FALSE(ConfigLookup::ConfigStringValueToBool("false"));
	EXPECT_FALSE(ConfigLookup::ConfigStringValueToBool("0"));
	EXPECT_FALSE(ConfigLookup::ConfigStringValueToBool(nullptr));
}

TEST_F(AampConfigTests, NetworkPersonaLoggingDefaultsOffAndCanBeEnabled)
{
	EXPECT_FALSE(mAampConfig->GetConfigValue(eAAMPConfig_EnableNetworkPersonaLogging));

	ConfigLookup lookup;
	std::string enabled("true");
	lookup.Process(mAampConfig.get(), AAMP_DEFAULT_SETTING,
		"enableNetworkPersonaLogging", enabled);

	EXPECT_TRUE(mAampConfig->GetConfigValue(eAAMPConfig_EnableNetworkPersonaLogging));
}

TEST_F(AampConfigTests, DeferredTrickplaySpeedChangedEventDefaultsOn)
{
	mAampConfig->Initialize();
	EXPECT_TRUE(mAampConfig->GetConfigValue(eAAMPConfig_DeferTrickplaySpeedChangedEvent));
}

TEST_F(AampConfigTests, Process)
{
	AampConfig aampConfig;
	ConfigLookup lookUp;
	std::string key("key");
	std::string emptyValue;
	std::string value("true");
	lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, key, value);
	
	ConfigLookupEntryBool LookupTableBool = mConfigLookupTableBool[0];
	lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableBool.cmdString, value);
	size_t size = ARRAY_SIZE(mConfigLookupTableBool);
	unsigned long i;
	for(i = 0; i< size; i++)
	{
		ConfigLookupEntryBool LookupTableBool = mConfigLookupTableBool[i];
		//Use GetConfigValue to get initial value, Send empty value & check with GetConfigValue that it's changed
		AAMPConfigSettingBool eCfg = mConfigLookupTableBool[i].configEnum;
		bool b1 = aampConfig.GetConfigValue(eCfg);
		lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableBool.cmdString, emptyValue);
		bool b2 = aampConfig.GetConfigValue(eCfg);
		EXPECT_NE(b1, b2);
		lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableBool.cmdString, value);
		b2 = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(b2, true);
		EXPECT_EQ(i, LookupTableBool.configEnum);
	}
	size = ARRAY_SIZE(mConfigLookupTableInt);
	for(i = 0; i< size; i++)
	{
		AAMPConfigSettingInt eCfg = mConfigLookupTableInt[i].configEnum;
		auto cfgInfo = mConfigLookupTableInt[eCfg];
		auto range = mConfigValueValidRange[cfgInfo.validRange];
		//Test Process command by using it to set a valid value (minValue) & checking that it gets set.
		value = std::to_string(range.minValue);
		ConfigLookupEntryInt LookupTableInt = mConfigLookupTableInt[i];
		lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableInt.cmdString, value);
		int result = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(result, range.minValue);
	}
	size = ARRAY_SIZE(mConfigLookupTableFloat);
	for(i = 0; i< size; i++)
	{
		AAMPConfigSettingFloat eCfg = mConfigLookupTableFloat[i].configEnum;
		auto cfgInfo = mConfigLookupTableFloat[eCfg];
		auto range = mConfigValueValidRange[cfgInfo.validRange];
		value = std::to_string(range.minValue);
		ConfigLookupEntryFloat LookupTableFloat = mConfigLookupTableFloat[i];
		lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableFloat.cmdString, value);
		double result = aampConfig.GetConfigValue(eCfg);
		EXPECT_DOUBLE_EQ(result, range.minValue);
	}
	size = ARRAY_SIZE(mConfigLookupTableString);
	for(i = 0; i< size; i++)
	{
		value = "Test Value";
		ConfigLookupEntryString LookupTableString = mConfigLookupTableString[i];
		lookUp.Process( &aampConfig, AAMP_DEFAULT_SETTING, LookupTableString.cmdString, value);
		AAMPConfigSettingString eCfg = mConfigLookupTableString[i].configEnum;
		std::string result = aampConfig.GetConfigValue(eCfg);
		EXPECT_STREQ(result.c_str(), value.c_str());
	}

	// Same as above tests but call Process with a value set in customJson struct & test that it gets set.
	customJson custom;
	custom.config = mConfigLookupTableString[0].cmdString;
	custom.configValue = "JSON Test";
	AAMPConfigSettingString eCfg = mConfigLookupTableString[0].configEnum;
	lookUp.Process(&aampConfig, custom);
	std::string result = aampConfig.GetConfigValue(eCfg);
	EXPECT_STREQ(result.c_str(), custom.configValue.c_str()) << "Process  custom json for cmdString: " << custom.config << " enum: " << mConfigLookupTableString[0].configEnum << " failed";
}


//createObject & deleteObject are helper functions for ProcessJson
static cJSON* createObject(const char* name, const char* valueStr, int numVal = 0)
{
	cJSON* obj = new cJSON;
	memset(obj,0, sizeof(*obj));
	obj->string = new char[strlen(name)+1];
	strcpy(obj->string, name);
	if(valueStr)
	{
		obj->valuestring = new char[strlen(valueStr)+1];
		strcpy(obj->valuestring, valueStr);
	}
	obj->type = numVal;
	obj->valueint = numVal;
	obj->valuedouble = numVal;
	return obj;
}

static void deleteObject(cJSON* obj)
{
	delete [] obj->string;
	delete [] obj->valuestring;
	delete obj;
}

TEST_F(AampConfigTests, ProcessJson)
{
	AampConfig aampConfig;
	ConfigLookup lookUp;
	
	cJSON* customVal1 = createObject("any text", "valueString1");
	cJSON* customValB = createObject(mConfigLookupTableBool[0].cmdString, "valueStringB");
	cJSON* customValNull = createObject(mConfigLookupTableBool[ARRAY_SIZE(mConfigLookupTableBool)-1].cmdString, NULL);
	cJSON* customValI = createObject(mConfigLookupTableInt[0].cmdString, "valueStringI");
	cJSON* customValF = createObject(mConfigLookupTableFloat[0].cmdString, "valueStringF");
	cJSON* customValS = createObject(mConfigLookupTableString[0].cmdString, "valueStringS");
	
	customJson customValues;
	std::vector<struct customJson> vCustom;

	//Process calls cJSON_GetObjectItem which looks along a list of child objects. If the "string" matches a value from the
	//mConfigLookupTable then configValue should be set to the value passed in and appended to a list. If valuestring is null the item should not be appended.
	customVal1->child = customValB;	
	lookUp.Process(&aampConfig, customVal1, customValues, vCustom);
	EXPECT_STREQ("valueStringB", vCustom[0].configValue.c_str());
	customVal1->child = customValI;
	lookUp.Process(&aampConfig, customVal1, customValues, vCustom);
	EXPECT_STREQ("valueStringI", vCustom[1].configValue.c_str());
	customVal1->child = customValF;
	lookUp.Process(&aampConfig, customVal1, customValues, vCustom);
	customVal1->child = customValS;
	lookUp.Process(&aampConfig, customVal1, customValues, vCustom);

	EXPECT_STREQ("valueStringB", vCustom[0].configValue.c_str());
	EXPECT_STREQ("valueStringI", vCustom[1].configValue.c_str());
	EXPECT_STREQ("valueStringF", vCustom[2].configValue.c_str());
	EXPECT_STREQ("valueStringS", vCustom[3].configValue.c_str());
	
	customVal1->child = customValNull;
	auto size = vCustom.size();
	lookUp.Process(&aampConfig, customVal1, customValues, vCustom);
	EXPECT_EQ(size, vCustom.size());
	
	deleteObject(customVal1);
	deleteObject(customValB);
	deleteObject(customValI);
	deleteObject(customValF);
	deleteObject(customValS);
	deleteObject(customValNull);
}


TEST_F(AampConfigTests, ProcessJsonSearch)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	ConfigLookup lookUp;
	//Create an object based on cmd string & look it up. Check that "Process" can set a value.
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableBool); i++)
	{
		//#define cJSON_True   (1 << 1)
		cJSON* searchObj = createObject(mConfigLookupTableBool[i].cmdString, "test text", 2);
		lookUp.Process(&aampConfig, AAMP_DEFAULT_SETTING, searchObj);
		AAMPConfigSettingBool cfgEnum = mConfigLookupTableBool[i].configEnum;
		bool result = aampConfig.GetConfigValue(cfgEnum);
		EXPECT_EQ(result, true);
		deleteObject(searchObj);
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableInt); i++)
	{
		AAMPConfigSettingInt cfgEnum = mConfigLookupTableInt[i].configEnum;
		auto cfgInfo = mConfigLookupTableInt[cfgEnum];
		auto range = mConfigValueValidRange[cfgInfo.validRange];
		cJSON* searchObj = createObject(mConfigLookupTableInt[i].cmdString, "test text", range.minValue);
		//Use "Process" to set a valid value and validate 
		lookUp.Process(&aampConfig, AAMP_DEFAULT_SETTING, searchObj);
		int result = aampConfig.GetConfigValue(cfgEnum);
		EXPECT_EQ(result, range.minValue) << "Failed to set minValue for " << cfgEnum;
		deleteObject(searchObj);
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableFloat); i++)
	{
		AAMPConfigSettingFloat cfgEnum = mConfigLookupTableFloat[i].configEnum;
		auto cfgInfo = mConfigLookupTableFloat[cfgEnum];
		auto range = mConfigValueValidRange[cfgInfo.validRange];
		cJSON* searchObj = createObject(mConfigLookupTableFloat[i].cmdString, "test text", range.minValue);
		lookUp.Process(&aampConfig, AAMP_DEFAULT_SETTING, searchObj);
		double result = aampConfig.GetConfigValue(cfgEnum);
		EXPECT_EQ(result, range.minValue) << "Failed to set minValue for " << cfgEnum;
		deleteObject(searchObj);
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableString); i++)
	{
		cJSON* searchObj = createObject(mConfigLookupTableString[i].cmdString, "test text");
		lookUp.Process(&aampConfig, AAMP_DEFAULT_SETTING, searchObj);
		AAMPConfigSettingString cfgEnum = mConfigLookupTableString[i].configEnum;
		std::string result = aampConfig.GetConfigValue(cfgEnum);
		EXPECT_STREQ(result.c_str(), "test text") << "Failed to set string for " << cfgEnum;
		deleteObject(searchObj);
	}
}

TEST_F(AampConfigTests, OperatorEqual)
{
	AampConfig aampConfigL, aampConfigR;
	aampConfigL.Initialize();
	aampConfigL = aampConfigR;
	//Now check L=R for all types

	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableBool); i++)
	{
		AAMPConfigSettingBool eCfg = mConfigLookupTableBool[i].configEnum;
		bool bResultL = aampConfigL.IsConfigSet(eCfg);
		bool bResultR = aampConfigR.IsConfigSet(eCfg);		
		EXPECT_EQ(bResultL, bResultR);
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableString); i++)
	{
		AAMPConfigSettingString eCfg = mConfigLookupTableString[i].configEnum;
		std::string resultL = aampConfigL.GetConfigValue(eCfg);
		std::string resultR = aampConfigR.GetConfigValue(eCfg);		
		EXPECT_STREQ(resultL.c_str(), resultR.c_str());
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableInt); i++)
	{
		AAMPConfigSettingInt eCfg = mConfigLookupTableInt[i].configEnum;
		int resultL = aampConfigL.GetConfigValue(eCfg);
		int resultR = aampConfigR.GetConfigValue(eCfg);		
		EXPECT_EQ(resultL, resultR);
	}
	for(auto i = 0; i < ARRAY_SIZE(mConfigLookupTableFloat); i++)
	{
		AAMPConfigSettingFloat eCfg = mConfigLookupTableFloat[i].configEnum;
		double resultL = aampConfigL.GetConfigValue(eCfg);
		double resultR = aampConfigR.GetConfigValue(eCfg);		
		EXPECT_DOUBLE_EQ(resultL, resultR);
	}
}

TEST_F(AampConfigTests, GetUserAgentString)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string str1 = aampConfig.GetUserAgentString();
	std::string str2 = aampConfig.GetConfigValue(eAAMPConfig_UserAgent);
	EXPECT_STREQ(str1.c_str(), str2.c_str());
}



static void testBoolSuccess(AampConfig& aampConfig, ConfigPriority owner)
{
	int bResult, bResult2;
	size_t MaxConfig = sizeof(mConfigLookupTableBool) / sizeof(mConfigLookupTableBool[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		AAMPConfigSettingBool eCfg = mConfigLookupTableBool[i].configEnum;
		//Get current setting & try & set to the opposite.
		bResult = aampConfig.IsConfigSet(eCfg);
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, !bResult));
		bResult2 = aampConfig.IsConfigSet(eCfg);
		EXPECT_NE(bResult, bResult2) << mConfigLookupTableBool[i].cmdString << " failed to set to " << !bResult;
		//Set back to original state and verify it's what we set it to
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, bResult));
		bResult2 = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(bResult, bResult2);
		aampConfig.GetConfigValue((AAMPConfigSettingBool)(MaxConfig+1)); //coverage
	}
}

static void testBoolFail(AampConfig& aampConfig, ConfigPriority owner)
{
	int bResult, bResult2;
	size_t MaxConfig = sizeof(mConfigLookupTableBool) / sizeof(mConfigLookupTableBool[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		AAMPConfigSettingBool eCfg = mConfigLookupTableBool[i].configEnum;
		//Get current setting & try & set to the opposite.
		bResult = aampConfig.IsConfigSet(eCfg);
		aampConfig.SetConfigValue(owner, eCfg, !bResult);
		bResult2 = aampConfig.IsConfigSet(eCfg);
		EXPECT_EQ(bResult, bResult2) << mConfigLookupTableBool[i].cmdString << " Was incorrectly able to set to " << !bResult;
	}
}

TEST_F(AampConfigTests, configSetGetBool)
{
	//Test with default owner then a higher priority owner which should succeed. Test with lower priority owner to ensure it isn't allowed to overwrite settings.
	AampConfig aampConfig;
	aampConfig.Initialize();
	AAMPConfigSettingBool cfg = mConfigLookupTableBool[0].configEnum;
	testBoolSuccess(aampConfig, AAMP_DEFAULT_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_DEFAULT_SETTING) << "Failed to set owner for: " << cfg;
	testBoolSuccess(aampConfig, AAMP_CUSTOM_DEV_CFG_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Failed to set owner for: " << cfg;
	testBoolFail(aampConfig, AAMP_TUNE_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Owner unexpectedly changed for: " << cfg;
}

static void testIntSuccess(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableInt) / sizeof(mConfigLookupTableInt[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		int iTest, iResult;
		AAMPConfigSettingInt eCfg = mConfigLookupTableInt[i].configEnum;

		ConfigValidRange validRange = mConfigLookupTableInt[i].validRange;
		size_t ranges = sizeof(mConfigValueValidRange)/sizeof(mConfigValueValidRange[0]);
		int minVal, maxVal;
		bool foundRange = false;
		for(int j=0; j<ranges; j++)
		{
			if(validRange == mConfigValueValidRange[j].type)
			{
				minVal = mConfigValueValidRange[j].minValue;
				maxVal = mConfigValueValidRange[j].maxValue;
				foundRange = true;
				break;
			}
		}
		EXPECT_EQ(foundRange, true);
		EXPECT_GE(maxVal, minVal);  //Max val should be >= min
		//Get current value before trying to set it.
		int initVal = aampConfig.GetConfigValue(eCfg);
		// Check it's between (or equal to) max & min values.
		EXPECT_GE(maxVal, initVal) << mConfigLookupTableInt[i].cmdString << " initVal: " << initVal << " should be <= Max: " << maxVal;
		EXPECT_LE(minVal, initVal) << mConfigLookupTableInt[i].cmdString << " initVal: " << initVal << " should be >= Min: " << minVal;
				
		//Try & set to a value > max.
		iTest = maxVal < INT_MAX ? maxVal + 1 : INT_MAX;
		// If the value is INT_MAX, it will pass and other cases it will fail. So skipping return value check
		aampConfig.SetConfigValue(owner, eCfg, iTest);
		iResult = aampConfig.GetConfigValue(eCfg);
		if(maxVal == INT_MAX)
		{
			EXPECT_EQ(iResult, INT_MAX)  << mConfigLookupTableInt[i].cmdString << " initVal: " << initVal; //Value should be INT_MAX
		}
		else
		{
			EXPECT_EQ(initVal, iResult)  << mConfigLookupTableInt[i].cmdString << " initVal: " << initVal; //Value should be unchanged from the start.
		}
				
		//Try & set to a value < min.
		initVal = aampConfig.GetConfigValue(eCfg);
		iTest = minVal > INT_MIN ? minVal - 1 : INT_MIN;
		EXPECT_FALSE(aampConfig.SetConfigValue(owner, eCfg, iTest));
		iResult = aampConfig.GetConfigValue(eCfg);
		if(minVal == INT_MIN)
		{
			EXPECT_EQ(iResult, INT_MIN)  << mConfigLookupTableInt[i].cmdString << "initVal: " << initVal;
		}
		else
		{
			//Value should be unchanged from the start.
			EXPECT_EQ(initVal, iResult)  << mConfigLookupTableInt[i].cmdString << " initVal: " << initVal << "Tried to set to: " << iTest << "result: " << iResult;
		}

		//Verify we can set to a value between min and max.
		iTest = minVal == maxVal ? maxVal : minVal + 1;
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, iTest));
		iResult = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(iTest, iResult) << mConfigLookupTableInt[i].cmdString << " result: " << iResult << " should be equal to test val: " << iTest;
		//Test return as a parameter.
		int iResult2 = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(iResult, iResult2) << mConfigLookupTableInt[i].cmdString << " result: " << iResult2 << " should be equal to test val: " << iTest;
		aampConfig.GetConfigValue((AAMPConfigSettingInt)(MaxConfig+1)); //coverage
	}
}

static void testIntFail(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableInt) / sizeof(mConfigLookupTableInt[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		int iTest, iResult;
		AAMPConfigSettingInt eCfg = mConfigLookupTableInt[i].configEnum;

		ConfigValidRange validRange = mConfigLookupTableInt[i].validRange;
		size_t ranges = sizeof(mConfigValueValidRange)/sizeof(mConfigValueValidRange[0]);
		int minVal, maxVal;
		bool foundRange = false;
		for(int j=0; j<ranges; j++)
		{
			if(validRange == mConfigValueValidRange[j].type)
			{
				minVal = mConfigValueValidRange[j].minValue;
				maxVal = mConfigValueValidRange[j].maxValue;
				foundRange = true;
				break;
			}
		}
		EXPECT_EQ(foundRange, true);
		//Get current value before trying to set it.
		int initVal = aampConfig.GetConfigValue(eCfg);
		iTest = minVal == maxVal ? maxVal : minVal + 1;
		aampConfig.SetConfigValue(owner, eCfg, iTest);
		//Check that we were unable to change the current value
		iResult = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(initVal, iResult) << mConfigLookupTableInt[i].cmdString << " result: " << iResult << " was incorrectly able to change: " << initVal;
	}
}

TEST_F(AampConfigTests, configSetGetInt)
{
	//Test with default owner then a higher priority owner which should succeed. Test with lower priority owner to ensure it isn't allowed to overwrite settings.
	AampConfig aampConfig;
	aampConfig.Initialize();
	AAMPConfigSettingInt cfg = mConfigLookupTableInt[0].configEnum;

	testIntSuccess(aampConfig, AAMP_DEFAULT_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_DEFAULT_SETTING) << "Failed to set owner for: " << cfg;
	testIntSuccess(aampConfig, AAMP_CUSTOM_DEV_CFG_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Failed to set owner for: " << cfg;
	testIntFail(aampConfig, AAMP_TUNE_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Owner unexpectedly changed for: " << cfg;
}

static void testFloatSuccess(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableFloat) / sizeof(mConfigLookupTableFloat[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		double dTest, dResult;
		AAMPConfigSettingFloat eCfg = mConfigLookupTableFloat[i].configEnum;
		
		ConfigValidRange validRange = mConfigLookupTableFloat[i].validRange;
		size_t ranges = sizeof(mConfigValueValidRange)/sizeof(mConfigValueValidRange[0]);
		double minVal, maxVal;
		bool foundRange = false;
		for(int j=0; j<ranges; j++)
		{
			if(validRange == mConfigValueValidRange[j].type)
			{
				minVal = mConfigValueValidRange[j].minValue;
				maxVal = mConfigValueValidRange[j].maxValue;
				foundRange = true;
				break;
			}
		}
		EXPECT_EQ(foundRange, true);
		EXPECT_GE(maxVal, minVal);  //Max val should be >= min
		//Get current value before trying to set it.
		double initVal = aampConfig.GetConfigValue(eCfg);
		// Check it's between (or equal to) max & min values.
		EXPECT_GE(maxVal, initVal) << mConfigLookupTableFloat[i].cmdString << " Init: " << initVal << " should be <= Max: " << maxVal;
		EXPECT_LE(minVal, initVal) << mConfigLookupTableFloat[i].cmdString << " Init: " << initVal << " should be >= Min: " << minVal;
				
		//Try & set to a value > max.
		initVal = aampConfig.GetConfigValue(eCfg);
		dTest = maxVal < maxDouble ? maxVal + 1 : maxDouble;
		EXPECT_FALSE(aampConfig.SetConfigValue(owner, eCfg, dTest));
		dResult = aampConfig.GetConfigValue(eCfg);
		if(maxVal == maxDouble)
		{
			EXPECT_DOUBLE_EQ(dResult, maxDouble)  << mConfigLookupTableInt[i].cmdString << " Init: " << initVal;
		}
		else
		{
			//Value should be unchanged from the start.
			EXPECT_DOUBLE_EQ(initVal, dResult)  << mConfigLookupTableInt[i].cmdString << " Init: " << initVal << " should  be unchanged but is now: " << dResult; 
		}
				
		//Try & set to a value < min.
		initVal = aampConfig.GetConfigValue(eCfg);
		dTest = minVal > minDouble ? minVal - 1.0 : minDouble;
		EXPECT_FALSE(aampConfig.SetConfigValue(owner, eCfg, dTest));
		dResult = aampConfig.GetConfigValue(eCfg);
		if(minVal == minDouble)
		{
			EXPECT_DOUBLE_EQ(dResult, minDouble)  << mConfigLookupTableFloat[i].cmdString << "Init: " << initVal;
		}
		else
		{
			//Value should be unchanged from the start.
			EXPECT_DOUBLE_EQ(initVal, dResult)  << mConfigLookupTableFloat[i].cmdString << " Init: " << initVal << "Tried to set to: " << dTest << "result: " << dResult << "min " << minVal;
		}

		//Verify we can set to a value between min and max.
		dTest = minVal/2 + maxVal/2;
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, dTest));
		dResult = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(dTest, dResult) << mConfigLookupTableFloat[i].cmdString << " result: " << dResult << " should be equal to test val: " << dTest;
		//Test double returned as a parameter.
		double dResult2 = aampConfig.GetConfigValue(eCfg);
		EXPECT_DOUBLE_EQ(dTest, dResult2)  << mConfigLookupTableFloat[i].cmdString << " result: " << dResult2 << " should be equal to test val: " << dTest;
		aampConfig.GetConfigValue((AAMPConfigSettingFloat)(MaxConfig+1)); //coverage
	}
}

static void testFloatFail(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableFloat) / sizeof(mConfigLookupTableFloat[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		double dTest, dResult;
		AAMPConfigSettingFloat eCfg = mConfigLookupTableFloat[i].configEnum;
		
		ConfigValidRange validRange = mConfigLookupTableFloat[i].validRange;
		size_t ranges = sizeof(mConfigValueValidRange)/sizeof(mConfigValueValidRange[0]);
		double minVal, maxVal;
		bool foundRange = false;
		for(int j=0; j<ranges; j++)
		{
			if(validRange == mConfigValueValidRange[j].type)
			{
				minVal = mConfigValueValidRange[j].minValue;
				maxVal = mConfigValueValidRange[j].maxValue;
				foundRange = true;
				break;
			}
		}
		EXPECT_EQ(foundRange, true);

		//Check the result is still the initial value as we don't have permission to change the setting.
		double dInit = aampConfig.GetConfigValue(eCfg);
		//Choose a valid value, 1/4 of the way between min & max. Needs to be different to the value set by previous owner so we can tell if this owner is able to set it.
		dTest = minVal/2 + (minVal/2 + maxVal/2) / 2 ;
		aampConfig.SetConfigValue(owner, eCfg, dTest);
		dResult = aampConfig.GetConfigValue(eCfg);
		EXPECT_EQ(dInit, dResult) << mConfigLookupTableFloat[i].cmdString << " result: " << dResult << " should be equal to init val: " << dInit;
	}
}

TEST_F(AampConfigTests, configSetGetFloat)
{
	//Test with default owner then a higher priority owner which should succeed. Test with lower priority owner to ensure it isn't allowed to overwrite settings.
	AampConfig aampConfig;
	aampConfig.Initialize();
	AAMPConfigSettingFloat cfg = mConfigLookupTableFloat[0].configEnum;
	testFloatSuccess(aampConfig, AAMP_DEFAULT_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_DEFAULT_SETTING) << "Failed to set owner for: " << cfg;
	testFloatSuccess(aampConfig, AAMP_CUSTOM_DEV_CFG_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Failed to set owner for: " << cfg;
	testFloatFail(aampConfig, AAMP_TUNE_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Owner unexpectedly changed for: " << cfg;
}

static void testStringSuccess(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableString) / sizeof(mConfigLookupTableString[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		AAMPConfigSettingString eCfg = mConfigLookupTableString[i].configEnum;
		std::string testString("Test string");
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, testString));
		//Test returned string
		std::string result = aampConfig.GetConfigValue(eCfg);
		EXPECT_STREQ(testString.c_str(), result.c_str()) << mConfigLookupTableString[i].cmdString << " result: " << result.c_str() << " should be equal to test val: " << testString.c_str();
		testString = "Different text";
		EXPECT_TRUE(aampConfig.SetConfigValue(owner, eCfg, testString));
		result = aampConfig.GetConfigValue(eCfg);
		EXPECT_STREQ(testString.c_str(), result.c_str())  << mConfigLookupTableString[i].cmdString << " result: " << result.c_str() << " should be equal to test val: " << testString.c_str();
		aampConfig.GetConfigValue((AAMPConfigSettingString)(MaxConfig+1)); //coverage
	}
}

static void testStringFail(AampConfig& aampConfig, ConfigPriority owner)
{
	size_t MaxConfig = sizeof(mConfigLookupTableString) / sizeof(mConfigLookupTableString[0]);
	for(int i = 0; i < MaxConfig; i++)
	{
		AAMPConfigSettingString eCfg = mConfigLookupTableString[i].configEnum;
		std::string testString("Test fail string");
		EXPECT_FALSE(aampConfig.SetConfigValue(owner, eCfg, testString));
		//Test returned string
		std::string result = aampConfig.GetConfigValue(eCfg);
		EXPECT_STRNE(testString.c_str(), result.c_str()) << mConfigLookupTableString[i].cmdString << " result: " << result.c_str() << " was incorrectly able to set: " << testString.c_str();
	}
}

TEST_F(AampConfigTests, configSetGetString)
{
	//Test with default owner then a higher priority owner which should succeed. Test with lower priority owner to ensure it isn't allowed to overwrite settings.
	AampConfig aampConfig;
	aampConfig.Initialize();
	AAMPConfigSettingString cfg = mConfigLookupTableString[0].configEnum;
	testStringSuccess(aampConfig, AAMP_DEFAULT_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_DEFAULT_SETTING) << "Failed to set owner for: " << cfg;
	testStringSuccess(aampConfig, AAMP_CUSTOM_DEV_CFG_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Failed to set owner for: " << cfg;
	testStringFail(aampConfig, AAMP_TUNE_SETTING);
	EXPECT_EQ(aampConfig.GetConfigOwner(cfg), AAMP_CUSTOM_DEV_CFG_SETTING) << "Owner unexpectedly changed for: " << cfg;
}

TEST_F(AampConfigTests, ProcessConfigTextBlankString)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("");
	EXPECT_FALSE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
}

//With no value supplied, the resulting value expected to be toggle/inverted of existing value
TEST_F(AampConfigTests, ProcessConfigTextNoValue)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("debug= ");
	bool bResult = aampConfig.GetConfigValue(eAAMPConfig_DebugLogging);
	EXPECT_TRUE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
	bool bResult2 = aampConfig.GetConfigValue(eAAMPConfig_DebugLogging);
	EXPECT_NE(bResult, bResult2);
}

TEST_F(AampConfigTests, ProcessConfigTextValidProperty)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("debug=1");
	EXPECT_TRUE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
	int configVal = aampConfig.GetConfigValue(eAAMPConfig_DebugLogging);
	EXPECT_EQ(configVal,1);
}

//With no value supplied, the resulting value expected to be toggle/inverted of existing value
TEST_F(AampConfigTests, ProcessConfigTextNoValue2)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("debug");
	bool bResult = aampConfig.GetConfigValue(eAAMPConfig_DebugLogging);
	EXPECT_TRUE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
	bool bResult2 = aampConfig.GetConfigValue(eAAMPConfig_DebugLogging);
	EXPECT_NE(bResult, bResult2);
}

// With whitespace, the config should not be applied
TEST_F(AampConfigTests, ProcessConfigTextWhiteSpace)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr(" ");
	EXPECT_FALSE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
}

// With just new line, the config should not be applied
TEST_F(AampConfigTests, ProcessConfigTextNewLine)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("\n");
	EXPECT_FALSE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
}

// With only value present, the config should not be applied
TEST_F(AampConfigTests, ProcessConfigTextNoKeyOnlyValue)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string trstr("=1");
	EXPECT_FALSE(aampConfig.ProcessConfigText(trstr,AAMP_OPERATOR_SETTING));
}

//channel map test for ProcessConfigJson
const std::string chmap = 
R"(
{
   "info":true,
   "progress":true,
   "licenseServerUrl":"https://example.com/license"
   "chmap": 
    [
      {
        "name": "ExampleChannel",
        "url": "http://example.com/ipvod6/ExampleMovie/manifest.mpd"
        
      }
    
   ],
   "drmConfig":
      {
        "name": "customData",
        "url": "http://example.com/ipvod6/ExampleMovie/manifest.mpd"
      }
}
)";

//"Custom" test for ProcessConfigJson
const std::string custom = 
R"(
{
  "info":true,
  "progress":false,
  "Custom":
   [
      {
        "url":"HBO",
        "progress":"false",
        "networkTimeout":"25",
        "defaultBitrate":"2500000"

      },
      {
        "playerId":"0",
        "progress":"true",
        "info":"true",
        "networkTimeout":"32",
        "defaultBitrate":"320000"
      },
      {
        "appName":"MyAppName",
        "playlistTimeout":"9",
        "progress":"true",
        "networkTimeout":"40"
     }

  ]
}
)";


TEST_F(AampConfigTests, ProcessConfigJson)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string url = "HBO";
	std::string appname = "appname";
	int playerId = 0;

	//Test Custom code
	//customFound should be false so this should fail
	EXPECT_EQ(aampConfig.CustomSearch(url, playerId, appname), false);
	cJSON *cfgdata = cJSON_Parse(custom.c_str());
	aampConfig.ProcessConfigJson(cfgdata, AAMP_DEV_CFG_SETTING);
	//This should have set customFound to true, so call CustomSearch here
	EXPECT_EQ(aampConfig.CustomSearch(url, playerId, appname), true);
	url = "";
	appname = "MyAppName";
	EXPECT_EQ(aampConfig.CustomSearch(url, playerId, appname), true);
	playerId = 1;
	EXPECT_EQ(aampConfig.CustomSearch(url, playerId, appname), true);

	// Clean up
	cJSON_Delete(cfgdata);
	//Test channel map code
	cfgdata = cJSON_Parse(chmap.c_str());
	aampConfig.ProcessConfigJson(cfgdata, AAMP_DEV_CFG_SETTING);
	// Test DRM config with preferredKeysystem "com.widevine.alpha"
	const std::string drmConfigJsonWidevine = R"(
		{
			"preferredAudioLanguage": "en",
			"nativeCCRendering": false,
			"offset": 3599,
			"drmConfig": {
				"preferredKeysystem": "com.widevine.alpha",
				"com.widevine.alpha": "https://widevine-license-url"
			}
		})";

	// Clean up
	cJSON_Delete(cfgdata);
	cfgdata = cJSON_Parse(drmConfigJsonWidevine.c_str());
	aampConfig.ProcessConfigJson(cfgdata, AAMP_DEV_CFG_SETTING);

	// Verify DRM config values for Widevine
	DRMSystems preferredKeySystem = (DRMSystems) aampConfig.GetConfigValue(eAAMPConfig_PreferredDRM);
	EXPECT_EQ(preferredKeySystem, eDRM_WideVine);

	std::string widevineUrl = aampConfig.GetConfigValue(eAAMPConfig_WVLicenseServerUrl);
	EXPECT_EQ(widevineUrl, "https://widevine-license-url");

	// Test DRM config with preferredKeysystem "com.microsoft.playready"
	const std::string drmConfigJsonPlayReady = R"(
	{
		"preferredAudioLanguage": "en",
		"nativeCCRendering": false,
		"offset": 3599,
		"drmConfig": {
			"preferredKeysystem": "com.microsoft.playready",
			"com.microsoft.playready": "https://playready-license-url"
		}
	})";

	// Clean up
	cJSON_Delete(cfgdata);
	cfgdata = cJSON_Parse(drmConfigJsonPlayReady.c_str());
	aampConfig.ProcessConfigJson(cfgdata, AAMP_DEV_CFG_SETTING);

	// Verify DRM config values for PlayReady
	preferredKeySystem = (DRMSystems)aampConfig.GetConfigValue(eAAMPConfig_PreferredDRM);
	EXPECT_EQ(preferredKeySystem, eDRM_PlayReady);

	std::string playreadyUrl = aampConfig.GetConfigValue(eAAMPConfig_PRLicenseServerUrl);
	EXPECT_EQ(playreadyUrl, "https://playready-license-url");

	// Test DRM config with preferredKeysystem "org.w3.clearkey"
	const std::string drmConfigJsonClearKey = R"(
	{
		"preferredAudioLanguage": "en",
		"nativeCCRendering": false,
		"offset": 3599,
		"drmConfig": {
			"preferredKeysystem": "org.w3.clearkey",
			"org.w3.clearkey": "https://clearkey-license-url"
		}
	})";

	// Clean up
	cJSON_Delete(cfgdata);
	cfgdata = cJSON_Parse(drmConfigJsonClearKey.c_str());
	aampConfig.ProcessConfigJson(cfgdata, AAMP_DEV_CFG_SETTING);

	// Verify DRM config values for ClearKey
	preferredKeySystem =(DRMSystems) aampConfig.GetConfigValue(eAAMPConfig_PreferredDRM);
	EXPECT_EQ(preferredKeySystem, eDRM_ClearKey);

	std::string clearkeyUrl = aampConfig.GetConfigValue(eAAMPConfig_CKLicenseServerUrl);
	EXPECT_EQ(clearkeyUrl, "https://clearkey-license-url");

	// Clean up
	cJSON_Delete(cfgdata);
}

TEST_F(AampConfigTests, GetAampConfigJSONStr)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	std::string str;
	aampConfig.GetAampConfigJSONStr(str);
}

TEST_F(AampConfigTests, ReadAampCfgJsonFile)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	FILE *fp = fopen("aampcfg.json", "w");
	if (fp)
	{
		fprintf(fp, "{\"info\":true,\"uriParameter\":\"hello\"}\n");
		fclose(fp);
	}
	EXPECT_CALL(*g_mockAampUtils, aamp_GetConfigPath("/opt/aampcfg.json")).WillOnce(Return("aampcfg.json"));
	bool retVal = aampConfig.ReadAampCfgJsonFile();
	EXPECT_EQ(retVal, true);
	EXPECT_EQ( AampLogManager::locked, true );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_INFO );
	std::string hello = aampConfig.GetConfigValue(eAAMPConfig_URIParameter);
	EXPECT_EQ("hello", hello);
}

TEST_F(AampConfigTests, ReadAampCfgTxtFile)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	FILE* fp = fopen("aamp.cfg", "w");
	if(fp)
	{
		fprintf(fp, "progress\n");
		fprintf(fp, "trace=true\n");
		fprintf(fp, "export AAMP_DEBUG_FETCH_INJECT=true\n");
		fclose(fp);
	}
	EXPECT_CALL(*g_mockAampUtils, aamp_GetConfigPath("/opt/aamp.cfg")).WillOnce(Return("aamp.cfg"));
	bool retVal = aampConfig.ReadAampCfgTxtFile();
	EXPECT_EQ(retVal, true);
	EXPECT_EQ( AampLogManager::locked, true );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_TRACE );
}

TEST_F(AampConfigTests, ReadAampCfgFromEnv)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	// Confirm the default values to verify they are modified when reading the env variable
	ASSERT_EQ( AampLogManager::locked, false );
	ASSERT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_WARN );

	const char *envConf = "trace=true";
	EXPECT_EQ(setenv("AAMP_CFG_TEXT", envConf, 1), 0) << "Failed to set env variable AAMP_CFG_TEXT";

	aampConfig.ReadAampCfgFromEnv();
	EXPECT_EQ( AampLogManager::locked, true );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_TRACE );
}

// Validates channel override config update in ProcessConfigText
TEST_F(AampConfigTests, ProcessConfigText)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	const char* result = aampConfig.GetChannelLicenseOverride("test");
	EXPECT_STREQ(result, NULL);
	std::string str = "*licenseServerUrl=test licence";
	EXPECT_TRUE(aampConfig.ProcessConfigText(str, AAMP_DEV_CFG_SETTING));
	result = aampConfig.GetChannelOverride("HBOCM");
	EXPECT_STREQ(result, NULL);
	result = aampConfig.GetChannelLicenseOverride("HBOCM");
	EXPECT_STREQ(result, "test");
	std::string str2 = "donut=";
	EXPECT_FALSE(aampConfig.ProcessConfigText(str2, AAMP_DEV_CFG_SETTING));
}


TEST_F(AampConfigTests, ReadOperatorConfiguration)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	setenv("AAMP_FORCE_AAC", "true", 1);
	setenv("AAMP_MIN_INIT_CACHE", "100", 1);
	setenv("CLIENT_SIDE_DAI", "true", 1);
	setenv("AAMP_ENABLE_WESTEROS_SINK", "1", 1);
	setenv("LOW_LATENCY_DASH", "1", 1);
	aampConfig.ReadOperatorConfiguration();
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_StereoOnly),true);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_InitialBuffer),100);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_EnableClientDai),true);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_UseWesterosSink),true);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_EnableLowLatencyDash),true);
}

TEST_F(AampConfigTests, ShowMiscConfiguration)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	aampConfig.ShowOperatorSetConfiguration();
	aampConfig.ShowAppSetConfiguration();
	aampConfig.ShowStreamSetConfiguration();
	aampConfig.ShowDefaultAampConfiguration();
	aampConfig.ShowDevCfgConfiguration();
	aampConfig.ShowAAMPConfiguration();
}

//Test RestoreConfiguration restores the value of previous owner for all different types
TEST_F(AampConfigTests, RestoreConfiguration)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_DisableEC3,true));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_DisableEC3, false)); //- so last owner == AAMP_DEFAULT_SETTING
	aampConfig.RestoreConfiguration(AAMP_STREAM_SETTING); //current owner == AAMP_STREAM_SETTING, last owner != AAMP_STREAM_SETTING
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_DisableEC3), true) << "Failed to restore previous owner's setting";

	int iResult = aampConfig.GetConfigValue(eAAMPConfig_MaxBitrate);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_MaxBitrate, iResult-1));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_MaxBitrate, iResult-2));
	aampConfig.RestoreConfiguration(AAMP_STREAM_SETTING);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_MaxBitrate), iResult-1) << "Failed to restore previous owner's setting";

	double dResult = aampConfig.GetConfigValue(eAAMPConfig_LiveOffset4K);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_LiveOffset4K, dResult-1));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_LiveOffset4K), dResult-1);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_LiveOffset4K, dResult-2));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_LiveOffset4K), dResult-2);
	aampConfig.RestoreConfiguration(AAMP_STREAM_SETTING);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_LiveOffset4K), dResult-1) << "Failed to restore previous owner's setting";

	aampConfig.GetConfigValue(eAAMPConfig_LRHContentType);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_LRHContentType, "test1"));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_LRHContentType, "test2"));
	aampConfig.RestoreConfiguration(AAMP_STREAM_SETTING);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_LRHContentType), "test1") << "Failed to restore previous owner's setting";

	//Coverage for ConfigureLogSettings
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_TraceLogging, false));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_DebugLogging, false));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_InfoLogging, false));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_WarnLogging, false));
	aampConfig.RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_WarnLogging, true));
	mAampConfig->ConfigureLogSettings();
	EXPECT_EQ( AampLogManager::locked, false );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_WARN );

//	aampConfig.RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
//	aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_InfoLogging, true);
//	mAampConfig->ConfigureLogSettings();
//	EXPECT_EQ( AampLogManager::locked, true );
//	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_INFO );

//	aampConfig.RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
//	aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_DebugLogging, true);
//	mAampConfig->ConfigureLogSettings();
//	EXPECT_EQ( AampLogManager::locked, true );
//	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_DEBUG );

//	aampConfig.RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
//	aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_TraceLogging, true);
//	mAampConfig->ConfigureLogSettings();
//	EXPECT_EQ( AampLogManager::locked, true );
//	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_TRACE );

	aampConfig.RestoreConfiguration(AAMP_CUSTOM_DEV_CFG_SETTING);
	bool bResult = aampConfig.GetConfigValue(eAAMPConfig_useRialtoSink);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useRialtoSink, false));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useRialtoSink), false);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_useRialtoSink, true));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useRialtoSink), true);
	aampConfig.RestoreConfiguration(AAMP_STREAM_SETTING);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useRialtoSink), false) << "Failed to restore previous owner's setting";
}

TEST_F(AampConfigTests, DoCustomSetting)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_DisableEC3,true));
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_DisableEC3), true);
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING,eAAMPConfig_DisableEC3, false));
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_DisableEC3), false);
	
	//Make a config change that DoCustomSetting should ignore
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_StereoOnly,false));
	aampConfig.DoCustomSetting(AAMP_DEFAULT_SETTING);
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_DisableEC3), false) << "DoCustomSetting changed a setting unexpectedly";

	//Make a config change that should cause DoCustomSetting to change a setting
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_StereoOnly,true));
	aampConfig.DoCustomSetting(AAMP_DEFAULT_SETTING);

	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_DisableEC3), true) << "DoCustomSetting failed to make a change";
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_APPLICATION_SETTING, eAAMPConfig_AuthToken, "test"));
	aampConfig.DoCustomSetting(AAMP_DEFAULT_SETTING);
}

/*
	useDirectRialto is consumed before the app can call InitAAMPConfig or
	before tune-time overrides apply, so overriding it after the player
	instance exists (stream/app/tune settings) has no effect; DoCustomSetting
	should revert such an attempt.
*/
TEST_F(AampConfigTests, DoCustomSettingRevertsDynamicUseDirectRialto)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	const bool defaultValue = aampConfig.GetConfigValue(eAAMPConfig_useDirectRialto);

	//Simulate an app attempting to flip it dynamically via InitAAMPConfig
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_APPLICATION_SETTING, eAAMPConfig_useDirectRialto, !defaultValue));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useDirectRialto), !defaultValue);

	aampConfig.DoCustomSetting(AAMP_APPLICATION_SETTING);

	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useDirectRialto), defaultValue) << "DoCustomSetting failed to revert a dynamic override of useDirectRialto";
}

/*
	harvestPath is a developer debug facility; applications, streams and tune-time
	overrides must not be able to choose where harvested files are written.
*/
TEST_F(AampConfigTests, HarvestPathRejectedFromAppStreamAndTune)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	EXPECT_FALSE(aampConfig.SetConfigValue(AAMP_APPLICATION_SETTING, eAAMPConfig_HarvestPath, std::string("/nvram")));
	EXPECT_FALSE(aampConfig.SetConfigValue(AAMP_STREAM_SETTING, eAAMPConfig_HarvestPath, std::string("/nvram")));
	EXPECT_FALSE(aampConfig.SetConfigValue(AAMP_TUNE_SETTING, eAAMPConfig_HarvestPath, std::string("/nvram")));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_HarvestPath), "");
	EXPECT_EQ(aampConfig.GetConfigOwner(eAAMPConfig_HarvestPath), AAMP_DEFAULT_SETTING);

	const std::string json = R"({"harvestPath":"/nvram"})";
	cJSON *cfgdata = cJSON_Parse(json.c_str());
	ASSERT_NE(cfgdata, nullptr);
	aampConfig.ProcessConfigJson(cfgdata, AAMP_APPLICATION_SETTING);
	cJSON_Delete(cfgdata);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_HarvestPath), "");

	std::string text = "harvestPath=/nvram";
	aampConfig.ProcessConfigText(text, AAMP_APPLICATION_SETTING);
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_HarvestPath), "");
}

TEST_F(AampConfigTests, HarvestPathAcceptedFromDeviceConfig)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_HarvestPath, std::string("/tmp/harvest")));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_HarvestPath), "/tmp/harvest");

	EXPECT_FALSE(aampConfig.SetConfigValue(AAMP_APPLICATION_SETTING, eAAMPConfig_HarvestPath, std::string("/nvram")));
	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_HarvestPath), "/tmp/harvest");
}

/*
	A useDirectRialto value set at device-config time (before the player instance is
	constructed) must be left untouched by DoCustomSetting.
*/
TEST_F(AampConfigTests, DoCustomSettingKeepsUseDirectRialtoSetAtDeviceConfigTime)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_useDirectRialto, true));
	aampConfig.DoCustomSetting(AAMP_DEV_CFG_SETTING);

	EXPECT_EQ(aampConfig.GetConfigValue(eAAMPConfig_useDirectRialto), true) << "DoCustomSetting incorrectly reverted a device-config-time setting";
}

/*
	useDirectRialto requires useMp4Demux (the only combination tested); DoCustomSetting
	should force useMp4Demux on if it wasn't already set.
*/
TEST_F(AampConfigTests, DoCustomSettingUseDirectRialtoForcesMp4Demux)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	// Clear useMp4Demux explicitly so the test doesn't depend on its default
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_UseMp4Demux, false));
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_useDirectRialto, true));
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_UseMp4Demux), false);

	aampConfig.DoCustomSetting(AAMP_DEV_CFG_SETTING);

	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_UseMp4Demux), true) << "useDirectRialto did not force useMp4Demux on";
}

/*
	IsUsingRialto() must report true if either the sink-based or direct Rialto
	config flag is set, and false only when both are unset.
*/
TEST_F(AampConfigTests, IsUsingRialto)
{
	AampConfig aampConfig;
	aampConfig.Initialize();

	// Clear useDirectRialto explicitly so the test doesn't depend on its default
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useDirectRialto, false));
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_useRialtoSink), false);
	EXPECT_EQ(aampConfig.IsConfigSet(eAAMPConfig_useDirectRialto), false);
	EXPECT_EQ(aampConfig.IsUsingRialto(), false) << "IsUsingRialto should be false when both flags are unset";

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useRialtoSink, true));
	EXPECT_EQ(aampConfig.IsUsingRialto(), true) << "IsUsingRialto should be true when only useRialtoSink is set";
	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useRialtoSink, false));

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useDirectRialto, true));
	EXPECT_EQ(aampConfig.IsUsingRialto(), true) << "IsUsingRialto should be true when only useDirectRialto is set";

	EXPECT_TRUE(aampConfig.SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_useRialtoSink, true));
	EXPECT_EQ(aampConfig.IsUsingRialto(), true) << "IsUsingRialto should be true when both flags are set";
}

/*
	Test IsConfigSet function without calling Initialize
	It is expected to return false for any config
*/
TEST_F(AampConfigTests, IsConfigSetNoInitialize)
{
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_TraceLogging));
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_InfoLogging));
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_WarnLogging));
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_useRialtoSink));
}

/*
	Test IsConfigSet function with the default values
	Log configs are expected to be disabled except warn logging
*/
TEST_F(AampConfigTests, IsConfigSetDefault)
{
	mAampConfig->Initialize();

	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_TraceLogging));
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_InfoLogging));
	ASSERT_EQ(true, mAampConfig->IsConfigSet(eAAMPConfig_WarnLogging));
	ASSERT_EQ(false, mAampConfig->IsConfigSet(eAAMPConfig_useRialtoSink));
}

/*
	Test GetConfigValue function without calling Initialize
	All config values are expected to be false or empty string
*/
TEST_F(AampConfigTests, GetConfigValueNoInitialize)
{
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_TraceLogging));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_InfoLogging));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_WarnLogging));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_useRialtoSink));

	ASSERT_EQ("", mAampConfig->GetConfigValue(eAAMPConfig_LogLevel));
}

/*
	Test GetConfigValue function with the default values
	Log configs are expected to be disabled except warn logging and log level is expected to be an empty string
*/
TEST_F(AampConfigTests, GetConfigValueDefault)
{
	mAampConfig->Initialize();

	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_TraceLogging));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_InfoLogging));
	ASSERT_EQ(true, mAampConfig->GetConfigValue(eAAMPConfig_WarnLogging));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_useRialtoSink));

	ASSERT_EQ("", mAampConfig->GetConfigValue(eAAMPConfig_LogLevel));
}

/*
	Test ConfigureLogSettings function without calling Initialize
	The method setLogLevel should not be called
*/
TEST_F(AampConfigTests, ConfigureLogSettingsNoInitialize)
{
	mAampConfig->ConfigureLogSettings();
}

/*
	Test ConfigureLogSettings function with the default values
	The default log level (WARN) is expected
*/
TEST_F(AampConfigTests, ConfigureLogSettingsDefault)
{
	mAampConfig->Initialize();
	mAampConfig->ConfigureLogSettings();
}

/*
	Test ConfigureLogSettings function after clearing eAAMPConfig_WarnLogging
	No log level is expected, so setLogLevel should not be called.
*/
TEST_F(AampConfigTests, ConfigureLogSettingsNoWarn)
{
	mAampConfig->Initialize();

	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_WarnLogging, false));
	ASSERT_EQ(false, mAampConfig->GetConfigValue(eAAMPConfig_WarnLogging));

	mAampConfig->ConfigureLogSettings();
}

/*
	Test ConfigureLogSettings function after setting the log configuration to "trace"
	TRACE log level is expected
*/
TEST_F(AampConfigTests, ConfigureLogSettingsTrace)
{
	std::string logLevel{"trace"};
	mAampConfig->Initialize();
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_LogLevel, logLevel.c_str()));
	mAampConfig->ConfigureLogSettings();
	ASSERT_EQ(logLevel.c_str(), mAampConfig->GetConfigValue(eAAMPConfig_LogLevel));
	EXPECT_EQ( AampLogManager::locked, true );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_TRACE );
}

/*
	Test ConfigureLogSettings function after setting the log configuration to "info"
	INFO log level is expected
*/
TEST_F(AampConfigTests, ConfigureLogSettingsInfo)
{
	std::string logLevel{"info"};
	mAampConfig->Initialize();
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_LogLevel, logLevel.c_str()));
	ASSERT_EQ(logLevel.c_str(), mAampConfig->GetConfigValue(eAAMPConfig_LogLevel));
	mAampConfig->ConfigureLogSettings();
	EXPECT_EQ( AampLogManager::locked, true );
	EXPECT_EQ( AampLogManager::aampLoglevel, eLOGLEVEL_INFO );
}

//helper functions for RestoreConfiguration test
const ConfigLookupEntryInt* GetDefaultValue(AAMPConfigSettingInt cfg)
{
	return mConfigLookupTableInt;
}

const ConfigLookupEntryBool* GetDefaultValue(AAMPConfigSettingBool cfg)
{
	return mConfigLookupTableBool;
}

const ConfigLookupEntryFloat* GetDefaultValue(AAMPConfigSettingFloat cfg)
{
	return mConfigLookupTableFloat;
}

const ConfigLookupEntryString* GetDefaultValue(AAMPConfigSettingString cfg)
{
	return mConfigLookupTableString;
}

template <typename T, typename KeyType>
void TestSetAndRestoreSingleConfig(AampConfig* config, ConfigPriority initialOwner, ConfigPriority restoreOwner,
									KeyType key, T initialValue, T newValue, T defaultValue)
{

	// Initialize configuration and set initial value and owner
	config->Initialize();
	EXPECT_TRUE(config->SetConfigValue(initialOwner, key, initialValue));
	ASSERT_EQ(initialValue, config->GetConfigValue(key));
	ASSERT_EQ(initialOwner, config->GetConfigOwner(key));

	// Update value and owner, and verify
	EXPECT_TRUE(config->SetConfigValue(restoreOwner, key, newValue));
	ASSERT_EQ(newValue, config->GetConfigValue(key));
	ASSERT_EQ(restoreOwner, config->GetConfigOwner(key));

	// Restore to previous owner/value and check
	config->RestoreConfiguration(restoreOwner, key);
	ASSERT_EQ(initialValue, config->GetConfigValue(key));
	ASSERT_EQ(initialOwner, config->GetConfigOwner(key));

	// Reinitialize and check default behavior
	config = std::unique_ptr<AampConfig>(new AampConfig()).release();
	config->Initialize();
	ASSERT_EQ(AAMP_DEFAULT_SETTING, config->GetConfigOwner(key));
	auto lookup = GetDefaultValue(key);
	EXPECT_EQ(lookup[key].defaultValue, config->GetConfigValue(key));

	// Test Restore with mismatching owner, should not restore
	EXPECT_TRUE(config->SetConfigValue(restoreOwner, key, newValue));
	config->RestoreConfiguration(static_cast<ConfigPriority>(AAMP_DEV_CFG_SETTING), key);
	ASSERT_EQ(newValue, config->GetConfigValue(key));
	ASSERT_EQ(restoreOwner, config->GetConfigOwner(key));
}

TEST_F(AampConfigTests, ResetSingleConfigurationTest)
{
	// Integer test
	TestSetAndRestoreSingleConfig<int, AAMPConfigSettingInt>(mAampConfig.get(), AAMP_APPLICATION_SETTING, AAMP_TUNE_SETTING,
															 eAAMPConfig_MinABRNWBufferRampDown, 399, 199,
															 mConfigLookupTableInt[eAAMPConfig_MinABRNWBufferRampDown].defaultValue);

	// Boolean test
	TestSetAndRestoreSingleConfig<bool, AAMPConfigSettingBool>(mAampConfig.get(), AAMP_APPLICATION_SETTING, AAMP_TUNE_SETTING,
															   eAAMPConfig_ForceLLDFlow, true, false,
															   mConfigLookupTableBool[eAAMPConfig_ForceLLDFlow].defaultValue);

	// Float test
	TestSetAndRestoreSingleConfig<float, AAMPConfigSettingFloat>(mAampConfig.get(), AAMP_APPLICATION_SETTING, AAMP_TUNE_SETTING,
																 eAAMPConfig_BWToGstBufferFactor, 1.23, 4.56,
																 static_cast<float>(mConfigLookupTableFloat[eAAMPConfig_BWToGstBufferFactor].defaultValue));

	// String test
	TestSetAndRestoreSingleConfig<std::string, AAMPConfigSettingString>(mAampConfig.get(), AAMP_APPLICATION_SETTING, AAMP_TUNE_SETTING,
																		eAAMPConfig_LicenseServerUrl, "initial", "new_value",
																		mConfigLookupTableString[eAAMPConfig_LicenseServerUrl].defaultValue);
}

/**
 * @brief Test eAAMPConfig_TLSVersion default configuration
 * 
 * Verifies that with default configuration, TLS version is set to CURL_SSLVERSION_TLSv1_2 (value 6).
 * This is the minimum required version, allowing libcurl to negotiate the best version supported
 * by both client and server, typically resulting in TLS1.3 on RDK devices.
 */
TEST_F(AampConfigTests, TLSVersionDefault)
{
	mAampConfig->Initialize();
	
	// Default should be CURL_SSLVERSION_TLSv1_2 (value 6)
	// This allows negotiation up to TLS1.3
	int tlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, 6) << "Default TLS version should be CURL_SSLVERSION_TLSv1_2 (6)";
	
	// Verify config owner is default
	EXPECT_EQ(mAampConfig->GetConfigOwner(eAAMPConfig_TLSVersion), AAMP_DEFAULT_SETTING);
}

/**
 * @brief Test eAAMPConfig_TLSVersion with supportTLS=393216
 * 
 * Verifies that setting supportTLS=393216 (CURL_SSLVERSION_MAX_TLSv1_2) forces the maximum
 * TLS version to TLSv1.2. This value is (6 << 16) which sets both minimum and maximum to TLS1.2.
 * 
 * CURL_SSLVERSION_MAX_TLSv1_2 = 0x60000 = 393216
 */
TEST_F(AampConfigTests, TLSVersionMaxTLS12)
{
	mAampConfig->Initialize();
	
	// Set TLS version to CURL_SSLVERSION_MAX_TLSv1_2 (393216)
	// This forces TLSv1.2 as the maximum version
	const int CURL_SSLVERSION_MAX_TLSv1_2 = 393216;
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_TLSVersion, CURL_SSLVERSION_MAX_TLSv1_2));
	
	int tlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, CURL_SSLVERSION_MAX_TLSv1_2) 
		<< "TLS version should be CURL_SSLVERSION_MAX_TLSv1_2 (393216) when explicitly set";
	
	// Verify config owner is DEV_CFG
	EXPECT_EQ(mAampConfig->GetConfigOwner(eAAMPConfig_TLSVersion), AAMP_DEV_CFG_SETTING);
}

/**
 * @brief Test eAAMPConfig_TLSVersion with aamp.cfg file
 * 
 * Verifies that TLS version can be configured via aamp.cfg file using the 'supportTLS' parameter.
 * Tests both default value and CURL_SSLVERSION_MAX_TLSv1_2 (393216).
 */
TEST_F(AampConfigTests, TLSVersionFromConfigFile)
{
	AampConfig aampConfig;
	aampConfig.Initialize();
	
	// Test default value first
	int defaultTlsVersion = aampConfig.GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(defaultTlsVersion, 6) << "Default TLS version from config should be 6";
	
	// Simulate loading from aamp.cfg with supportTLS=393216
	std::string configText = "supportTLS=393216";
	EXPECT_TRUE(aampConfig.ProcessConfigText(configText, AAMP_DEV_CFG_SETTING));
	
	int tlsVersion = aampConfig.GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, 393216) 
		<< "TLS version should be 393216 after loading from config file";
}

/**
 * @brief Test eAAMPConfig_TLSVersion with curl verbose logging enabled
 * 
 * Verifies that TLS version configuration works correctly when curl verbose logging
 * is enabled (curl=true). This allows verification of TLS version negotiation in logs.
 */
TEST_F(AampConfigTests, TLSVersionWithCurlLogging)
{
	mAampConfig->Initialize();
	
	// Enable curl verbose logging
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEFAULT_SETTING, eAAMPConfig_CurlLogging, true));
	EXPECT_TRUE(mAampConfig->GetConfigValue(eAAMPConfig_CurlLogging)) 
		<< "Curl logging should be enabled";
	
	// Test default TLS version with logging enabled
	int defaultTlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(defaultTlsVersion, 6) 
		<< "Default TLS version should be 6 even with curl logging enabled";
	
	// Set to MAX_TLSv1_2 and verify
	const int CURL_SSLVERSION_MAX_TLSv1_2 = 393216;
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_TLSVersion, CURL_SSLVERSION_MAX_TLSv1_2));
	
	int tlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, CURL_SSLVERSION_MAX_TLSv1_2) 
		<< "TLS version should be 393216 with curl logging enabled";
}

/**
 * @brief Test eAAMPConfig_TLSVersion range validation
 * 
 * Verifies that TLS version values are validated against the valid range
 * (CURL_SSLVERSION_DEFAULT to CURL_SSLVERSION_MAX_LAST).
 */
TEST_F(AampConfigTests, TLSVersionRangeValidation)
{
	mAampConfig->Initialize();
	
	// Valid values within range should be accepted
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_TLSVersion, 6));
	EXPECT_EQ(mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion), 6);
	
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_TLSVersion, 7));
	EXPECT_EQ(mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion), 7);
	
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_DEV_CFG_SETTING, eAAMPConfig_TLSVersion, 393216));
	EXPECT_EQ(mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion), 393216);
}

/**
 * @brief Test eAAMPConfig_TLSVersion for both media segments and manifests
 * 
 * Verifies that the same TLS version configuration applies to both media segments
 * and manifest downloads, ensuring consistent TLS negotiation across all HTTPS downloads.
 */
TEST_F(AampConfigTests, TLSVersionAppliesGlobally)
{
	mAampConfig->Initialize();
	
	// The TLS version setting should apply globally to all HTTPS connections
	// (both media segments and manifests use the same configuration)
	const int CURL_SSLVERSION_TLSv1_2 = 6;
	
	int tlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, CURL_SSLVERSION_TLSv1_2) 
		<< "TLS version configuration should apply to all downloads (media and manifests)";
	
	// Verify that changing the value affects the global setting
	const int CURL_SSLVERSION_MAX_TLSv1_2 = 393216;
	EXPECT_TRUE(mAampConfig->SetConfigValue(AAMP_OPERATOR_SETTING, eAAMPConfig_TLSVersion, CURL_SSLVERSION_MAX_TLSv1_2));
	
	tlsVersion = mAampConfig->GetConfigValue(eAAMPConfig_TLSVersion);
	EXPECT_EQ(tlsVersion, CURL_SSLVERSION_MAX_TLSv1_2) 
		<< "Updated TLS version should apply globally";
	
	EXPECT_EQ(mAampConfig->GetConfigOwner(eAAMPConfig_TLSVersion), AAMP_OPERATOR_SETTING)
		<< "Config owner should be OPERATOR_SETTING";
}
/**
 * @brief VOD ad-break lookahead: default value is positive (> 0).
 */
TEST_F(AampConfigTests, VodAdBreakLookahead_DefaultIsPositive)
{
        mAampConfig->Initialize();
        int val = mAampConfig->GetConfigValue(eAAMPConfig_VodAdBreakLookaheadSec);
        EXPECT_GT(val, 0) << "Default vodAdBreakLookaheadSec should be > 0 (DEFAULT_VOD_ADBREAK_LOOKAHEAD_SEC = "
                          << DEFAULT_VOD_ADBREAK_LOOKAHEAD_SEC << ")";
        EXPECT_EQ(val, DEFAULT_VOD_ADBREAK_LOOKAHEAD_SEC)
                << "Default vodAdBreakLookaheadSec should match the compile-time constant";
}

/**
 * @brief VOD ad-break lookahead: JSON key "vodAdBreakLookaheadSec" round-trips
 *        through ProcessConfigJson at APPLICATION priority.
 */
TEST_F(AampConfigTests, VodAdBreakLookahead_JsonRoundTrip)
{
        mAampConfig->Initialize();
        const std::string json = R"({"vodAdBreakLookaheadSec":10})";
        cJSON *cfgdata = cJSON_Parse(json.c_str());
        ASSERT_NE(cfgdata, nullptr) << "cJSON_Parse failed";
        mAampConfig->ProcessConfigJson(cfgdata, AAMP_APPLICATION_SETTING);
        cJSON_Delete(cfgdata);

        int val = mAampConfig->GetConfigValue(eAAMPConfig_VodAdBreakLookaheadSec);
        EXPECT_EQ(val, 10) << "vodAdBreakLookaheadSec should round-trip to 10 via JSON";
}

/**
 * @brief VOD ad-break lookahead: a negative value set via JSON is rejected
 *        by the config layer (valid range is [0, INT_MAX]); the value remains
 *        at the default after the rejected set attempt.
 */
TEST_F(AampConfigTests, VodAdBreakLookahead_NegativeRejected)
{
        // AampConfig enforces the configured range and rejects out-of-range values.
        // A negative lookahead is outside the valid range, so the value must remain
        // at the default after the rejected set attempt.
        mAampConfig->Initialize();
        const std::string json = R"({"vodAdBreakLookaheadSec":-3})";
        cJSON *cfgdata = cJSON_Parse(json.c_str());
        ASSERT_NE(cfgdata, nullptr) << "cJSON_Parse failed";
        mAampConfig->ProcessConfigJson(cfgdata, AAMP_APPLICATION_SETTING);
        cJSON_Delete(cfgdata);

        int val = mAampConfig->GetConfigValue(eAAMPConfig_VodAdBreakLookaheadSec);
        EXPECT_EQ(val, DEFAULT_VOD_ADBREAK_LOOKAHEAD_SEC)
                << "AampConfig rejects out-of-range negative values; default should be preserved";
}