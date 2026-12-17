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
#include <cmath>

//include the google test dependencies
#include <gtest/gtest.h>

// unit under test
#include "lstring.hpp"
#include <assert.h>
#include <string.h>

struct ParseAttrListExpected
{
	const char *attr;
	const char *value;
};

#define CONTEXT_NAME "My Context"
#define CONTEXT_COUNT 8

struct ParseAttrListContext
{
	const char *name;
	int count;
	const ParseAttrListExpected *expected;
};

static void ParseAttrListCb( lstring attr, lstring value, void *context )
{
	ParseAttrListContext *ctx = (ParseAttrListContext *)context;
	const ParseAttrListExpected *expected = ctx->expected;
	assert( strcmp(ctx->name,CONTEXT_NAME)==0 );
	assert( ctx->count < CONTEXT_COUNT );
	std::string attrString = attr.tostring();
	std::string valueString = value.tostring();
	std::cout << "\t" << attrString << "\n";
	std::cout << "\t\t" << valueString << "\n";
	ASSERT_TRUE( attrString == expected[ctx->count].attr );
	ASSERT_TRUE( valueString == expected[ctx->count].value );
	ctx->count++;
	std::cout << "\t\t\t" << value.GetAttributeValueString() << "\n";
}

// ------------------------------
// SUCCESS CASES
// ------------------------------
TEST(LStringAtofTest, BasicIntegers)
{
	EXPECT_DOUBLE_EQ(lstring("123",3).atof(), 123.0);
	EXPECT_DOUBLE_EQ(lstring("0",1).atof(), 0.0);
	EXPECT_DOUBLE_EQ(lstring("-123",4).atof(), -123.0);
}

TEST(LStringAtofTest, BasicDecimals)
{
	EXPECT_DOUBLE_EQ(lstring("45.67",5).atof(), 45.67);
	EXPECT_DOUBLE_EQ(lstring("45.",3).atof(), 45.0);
	EXPECT_DOUBLE_EQ(lstring(".25",3).atof(), 0.25);
	EXPECT_DOUBLE_EQ(lstring("-.75",4).atof(), -0.75);
}

TEST(LStringAtofTest, LeadingWhitespace)
{
	EXPECT_DOUBLE_EQ(lstring("   3.14",7).atof(), 3.14);
}

TEST(LStringAtofTest, StopsOnNonNumericAfterNumber)
{
	EXPECT_DOUBLE_EQ(lstring("25,extra",8).atof(), 25.0);
	EXPECT_DOUBLE_EQ(lstring("3.25e",5).atof(), 3.25);
	EXPECT_DOUBLE_EQ(lstring("3.25xyz",7).atof(), 3.25);
	EXPECT_DOUBLE_EQ(lstring("3.1x5",5).atof(), 3.1);
	EXPECT_DOUBLE_EQ(lstring("3.x",3).atof(), 3.0);
	EXPECT_DOUBLE_EQ(lstring("4.55    ",8).atof(), 4.55);

	EXPECT_NEAR(lstring("4.55NaN    ",4).atof(), 4.55,1e-12);
	EXPECT_NEAR(lstring("4.55NaN    ",7).atof(), 4.55,1e-12);
	EXPECT_NEAR(lstring("4.55NaN",7).atof(), 4.55,1e-12);
	EXPECT_NEAR(lstring("4.55NaN    ",11).atof(), 4.55,1e-12);
}

// ------------------------------
// FAILURE CASES
// ------------------------------
TEST(LStringAtofTest, OnlyDecimalPoint)
{
	EXPECT_DOUBLE_EQ(lstring(".",1).atof(),0.0);
}

TEST(LStringAtofTest, MultipleDecimalPoints)
{
	EXPECT_DOUBLE_EQ(lstring("12.34.56",8).atof(),0.0);
	EXPECT_NEAR(lstring("12.34.56",5).atof(),12.34,1e-12);
}

TEST(LStringAtofTest, InvalidStartingCharacter)
{
	EXPECT_DOUBLE_EQ(lstring("abc",3).atof(),0.0);
}

TEST(LStringAtofTest, EmptyString)
{
	EXPECT_DOUBLE_EQ(lstring("",0).atof(),0.0);
}

TEST(LStringAtofTest, OnlyWhitespace)
{
	EXPECT_DOUBLE_EQ(lstring("    ",4).atof(),0.0);
	EXPECT_DOUBLE_EQ(lstring("    ",3).atof(),0.0);
}

TEST(LStringAtofTest, DoubleDot)
{
	EXPECT_DOUBLE_EQ(lstring("..25",4).atof(),0.0);
}

TEST(lstring, test1)
{
	const double epsilon = 0.00001;
	lstring emptystring;
	ASSERT_TRUE( emptystring.empty() );
	ASSERT_TRUE( emptystring.peekLastChar()==0 );
	ASSERT_TRUE( emptystring.popFirstChar()==0 );
	
	lstring simplestring("foo",3);
	ASSERT_TRUE( !simplestring.empty() );
	ASSERT_TRUE( simplestring.length()==3 );
	ASSERT_TRUE( simplestring.peekLastChar()=='o' );
	ASSERT_TRUE( simplestring.popFirstChar()=='f' );
	ASSERT_TRUE( simplestring.length()==2 );
	
	lstring trimstring("happy birthday",5);
	assert( trimstring.length()==5 );
	std::string temp = trimstring.tostring();
	ASSERT_TRUE( temp.length() == 5 );
	ASSERT_TRUE( temp == "happy" );
	
	lstring istring("314",3);
	ASSERT_TRUE( istring.atoll() == 314 );

	const char *text = "the quick brown fox jumped over the lazy dog";
	lstring searchText(text,strlen(text));
	ASSERT_TRUE( 0 == searchText.find('t') );
	ASSERT_TRUE( 16 == searchText.find('f') );
	ASSERT_TRUE( 25 == searchText.find('d') );
	ASSERT_TRUE( 44 == searchText.find('?') );
	
	ASSERT_TRUE( searchText.removePrefix("tx") == false );
	ASSERT_TRUE( searchText.removePrefix("the quick") == true );
	ASSERT_TRUE( searchText.getLen() == 44-9 );
	ASSERT_TRUE( searchText.tostring() == text+9);
	
	int line = 0;
	const char *lineText = "apple\r\n"
	"banana\rcake\n"
	"donut\n"
	"\regg\r\r\r\n"
	"food";
	lstring lines( lineText,strlen(lineText) );
	while( !lines.empty() )
	{
		lstring part = lines.mystrpbrk();
		std::cout << "#" << line++ << ": '" << part.tostring() << "'\n";
	}
	
	lstring string1("hello, hi",9);
	
	std::cout << string1.tostring() << "\n";
	
	{
		const char *attrString = "#EXT-X-MEDIA:TYPE=AUDIO,URI=\"playlist_a-eng-0384k-aac-6c.mp4.m3u8\",GROUP-ID=\"default-audio-group\",LANGUAGE=\"en\",NAME=\"stream_6\",DEFAULT=YES,AUTOSELECT=YES,CHANNELS=\"6\"";
		const struct ParseAttrListExpected expected[CONTEXT_COUNT]
		{
			{"#EXT-X-MEDIA:TYPE","AUDIO"},
			{"URI","\"playlist_a-eng-0384k-aac-6c.mp4.m3u8\""},
			{"GROUP-ID","\"default-audio-group\""},
			{"LANGUAGE","\"en\""},
			{"NAME","\"stream_6\""},
			{"DEFAULT","YES"},
			{"AUTOSELECT","YES"},
			{"CHANNELS","\"6\""}
		};
		lstring attrList( attrString,strlen(attrString) );
		struct ParseAttrListContext context;
		context.name = CONTEXT_NAME;
		context.count = 0;
		context.expected = expected;
		attrList.ParseAttrList( ParseAttrListCb, &context );
	}
	
	
	{
		const char *attrString = "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"captions\",NAME=\"ENG\",DEFAULT=YES,AUTOSELECT=YES,FORCED=NO,LANGUAGE=\"eng\",URI=\"vtt/playlist.m3u8\"\0\0";
		const struct ParseAttrListExpected expected[CONTEXT_COUNT]
		{
			{"#EXT-X-MEDIA:TYPE","SUBTITLES"},
			{"GROUP-ID","\"captions\""},
			{"NAME","\"ENG\""},
			{"DEFAULT","YES"},
			{"AUTOSELECT","YES"},
			{"FORCED","NO"},
			{"LANGUAGE","\"eng\""},
			{"URI","\"vtt/playlist.m3u8\""},
		};
		lstring attrList( attrString,strlen(attrString)+2 );
		struct ParseAttrListContext context;
		context.name = CONTEXT_NAME;
		context.count = 0;
		context.expected = expected;
		attrList.ParseAttrList( ParseAttrListCb, &context );
	}
}



}


// ---- RealignVodPeriodSegments ----
// Playlists model the HLS VOD ad-break layout: the first segment after the
// last #EXT-X-DISCONTINUITY (seg-677) belongs to the pre-ad period, and the
// SCTE35 tags should directly follow the discontinuity.

static std::vector<uint8_t> ToBytes( const std::string &s )
{
	return std::vector<uint8_t>( s.begin(), s.end() );
}

static std::string ToString( const std::vector<uint8_t> &v )
{
	return std::string( v.begin(), v.end() );
}

static const char *kHeader =
	"#EXTM3U\n#EXT-X-VERSION:6\n#EXT-X-PLAYLIST-TYPE:VOD\n#EXT-X-DISCONTINUITY\n";
static const char *kScte =
	"#EXT-X-SCTE35:CUE=\"AAA\",CUE-OUT\n#EXT-X-SCTE35:CUE=\"BBB\",CUE-IN\n";
static const char *kKeyMap =
	"#EXT-X-KEY:METHOD=NONE\n#EXT-X-MAP:URI=\"init.mp4\"\n";

static std::string Seg( const char *dur, const char *name )
{
	return std::string("#EXTINF:") + dur + ",\n" + name + "\n";
}

// video: seg-677 is in the last period, before the SCTE35 tags
static std::string MisalignedVideo( void )
{
	return std::string(kHeader) + kKeyMap
		+ Seg("2.002","seg-674") + Seg("2.002","seg-675") + Seg("2.002","seg-676")
		+ "#EXT-X-DISCONTINUITY\n" + kKeyMap
		+ Seg("2.002","ad-1") + Seg("2.002","ad-2")
		+ "#EXT-X-DISCONTINUITY\n" + kKeyMap
		+ Seg("2.995","seg-677") + kScte
		+ Seg("2.002","seg-678") + Seg("2.002","seg-679")
		+ "#EXT-X-ENDLIST\n";
}

// video as it should be: seg-677 ends the pre-ad period, SCTE35 right after the discontinuity
static std::string AlignedVideo( void )
{
	return std::string(kHeader) + kKeyMap
		+ Seg("2.002","seg-674") + Seg("2.002","seg-675") + Seg("2.002","seg-676")
		+ Seg("2.995","seg-677")
		+ "#EXT-X-DISCONTINUITY\n" + kKeyMap
		+ Seg("2.002","ad-1") + Seg("2.002","ad-2")
		+ "#EXT-X-DISCONTINUITY\n" + kScte + kKeyMap
		+ Seg("2.002","seg-678") + Seg("2.002","seg-679")
		+ "#EXT-X-ENDLIST\n";
}

static std::string Audio( const char *lastPreAdDuration )
{
	return std::string(kHeader) + kKeyMap
		+ Seg("2.002","a-674") + Seg("2.002","a-675") + Seg("2.002","a-676")
		+ Seg(lastPreAdDuration,"a-677")
		+ "#EXT-X-DISCONTINUITY\n" + kKeyMap
		+ Seg("2.002","a-ad-1") + Seg("2.002","a-ad-2")
		+ "#EXT-X-DISCONTINUITY\n" + kScte + kKeyMap
		+ Seg("2.002","a-678") + Seg("2.002","a-679")
		+ "#EXT-X-ENDLIST\n";
}

TEST(RealignVodPeriodSegments, MovesSegmentAndScteTags)
{
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	EXPECT_TRUE( RealignVodPeriodSegments( video, ToBytes( Audio("2.995") ) ) );
	EXPECT_EQ( ToString( video ), AlignedVideo() );
}

TEST(RealignVodPeriodSegments, DurationWithinToleranceStillMoves)
{
	// 12 ms difference is inside the 100 ms tolerance
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	EXPECT_TRUE( RealignVodPeriodSegments( video, ToBytes( Audio("3.007") ) ) );
	EXPECT_EQ( ToString( video ), AlignedVideo() );
}

TEST(RealignVodPeriodSegments, DurationOutsideToleranceUnchanged)
{
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	EXPECT_FALSE( RealignVodPeriodSegments( video, ToBytes( Audio("3.300") ) ) );
	EXPECT_EQ( ToString( video ), MisalignedVideo() );
}

TEST(RealignVodPeriodSegments, AlreadyAlignedUnchanged)
{
	std::vector<uint8_t> video = ToBytes( AlignedVideo() );
	EXPECT_FALSE( RealignVodPeriodSegments( video, ToBytes( Audio("2.995") ) ) );
	EXPECT_EQ( ToString( video ), AlignedVideo() );
}

TEST(RealignVodPeriodSegments, SecondRunIsNoOp)
{
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	const std::vector<uint8_t> audio = ToBytes( Audio("2.995") );
	EXPECT_TRUE( RealignVodPeriodSegments( video, audio ) );
	EXPECT_FALSE( RealignVodPeriodSegments( video, audio ) );
	EXPECT_EQ( ToString( video ), AlignedVideo() );
}

TEST(RealignVodPeriodSegments, AudioAgainstOriginalVideoUnchanged)
{
	std::vector<uint8_t> audio = ToBytes( Audio("2.995") );
	EXPECT_FALSE( RealignVodPeriodSegments( audio, ToBytes( MisalignedVideo() ) ) );
	EXPECT_EQ( ToString( audio ), Audio("2.995") );
}

TEST(RealignVodPeriodSegments, LivePlaylistUnchanged)
{
	std::string live = MisalignedVideo();
	live.erase( live.find("#EXT-X-ENDLIST\n") );
	std::vector<uint8_t> video = ToBytes( live );
	EXPECT_FALSE( RealignVodPeriodSegments( video, ToBytes( Audio("2.995") ) ) );
	EXPECT_EQ( ToString( video ), live );
}

TEST(RealignVodPeriodSegments, PeriodCountMismatchUnchanged)
{
	std::string audio = Audio("2.995");
	audio.insert( audio.find("#EXT-X-ENDLIST"), "#EXT-X-DISCONTINUITY\n" + Seg("2.002","extra") );
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	EXPECT_FALSE( RealignVodPeriodSegments( video, ToBytes( audio ) ) );
	EXPECT_EQ( ToString( video ), MisalignedVideo() );
}

TEST(RealignVodPeriodSegments, EmptyInputsUnchanged)
{
	std::vector<uint8_t> empty;
	EXPECT_FALSE( RealignVodPeriodSegments( empty, empty ) );
	EXPECT_TRUE( empty.empty() );
	std::vector<uint8_t> video = ToBytes( MisalignedVideo() );
	EXPECT_FALSE( RealignVodPeriodSegments( video, empty ) );
	EXPECT_EQ( ToString( video ), MisalignedVideo() );
}
