/*
 * If not stated otherwise in this file or this component's license file the
 * following copyright and licenses apply:
 *
 * Copyright 2018 RDK Management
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

/**
 * @file jsbindings.cpp
 * @brief JavaScript bindings for AAMP
 */
#include <JavaScriptCore/JavaScript.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "jsbindings-version.h"
#include "jsutils.h"
#include "main_aamp.h"
#include <mutex>
#include "PlayerCCManager.h"

static class PlayerInstanceAAMP* _allocated_aamp = NULL;
static std::mutex jsMutex;

extern void ClearAAMPPlayerInstances();

extern "C"
{
	/**
	 * @brief Get the global JS execution context
	 * @param[in] JSContextRef JS execution context
	 * @retval global execution context
	 */
	JS_EXPORT JSGlobalContextRef JSContextGetGlobalContext(JSContextRef);

	JSObjectRef AAMP_JS_AddEventTypeClass(JSGlobalContextRef context);
	void aamp_ApplyPageHttpHeaders(PlayerInstanceAAMP *);
}
class AAMP_JSListener;
/**
 * @struct AAMP_JS
 * @brief Data structure of AAMP object
 */
struct AAMP_JS
{
	JSGlobalContextRef _ctx;
	class PlayerInstanceAAMP* _aamp;
	std::shared_ptr<AAMP_JSListener> _listeners;
	int  iPlayerId; /*An int variable iPlayerID to store Playerid */
        bool bInfoEnabled; /*A bool variable bInfoEnabled for INFO logging check*/
	JSObjectRef _eventType;
	JSObjectRef _subscribedTags;
	JSObjectRef _promiseCallback;	/* Callback function for JS promise resolve/reject.*/
};

/**
 * @brief callback invoked when AAMP is used along with 'new'
 * @param[in] context JS execution context
 * @param[in] constructor JSObject that is the constructor being called
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSObject that is the constructor's return value
 */
static JSObjectRef AAMP_class_constructor(JSContextRef context, JSObjectRef constructor, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	*exception = aamp_GetException(context, AAMPJS_GENERIC_ERROR, "Cannot create an object of AAMP");
	return NULL;
}

/**
 * @brief Callback invoked from JS to get the closedCaptionEnabled property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_closedCaptionEnabled(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	
        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
              	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.closedCaptionEnabled on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set the closedCaptionEnabled property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_closedCaptionEnabled(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.closedCaptionEnabled on instances of AAMP");
		return false;
	}
	return true;
}

/**
 * @brief Callback invoked from JS to get the initialBufferTime property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_initialBufferTime(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{

        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.initialBufferTime on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set the initialBufferTime property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_initialBufferTime(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.initialBufferTime on instances of AAMP");
		return false;
	}
	return true;
}

/**
 * @brief Callback invoked from JS to get the trickPlayEnabled property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_trickPlayEnabled(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{		
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.trickPlayEnabled on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set the trickPlayEnabled property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_trickPlayEnabled(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{

        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.trickPlayEnabled on instances of AAMP");
		return false;
	}
	return true;
}

/**
 * @brief Callback invoked from JS to get the EventType property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_EventType(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.EventType on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return pAAMP->_eventType;
}

/**
 * @brief Callback invoked from JS to get the mediaType property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_MediaType(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
         	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.mediaType on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (pAAMP->_aamp->IsLive())
	{
		return aamp_CStringToJSValue(context, "live");
	}
	else
	{
		return aamp_CStringToJSValue(context, "vod");
	}
}

/**
 * @brief Callback invoked from JS to get the version property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_Version(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.version on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	return aamp_CStringToJSValue(context, AAMP_UNIFIED_VIDEO_ENGINE_VERSION);
}

/**
 * @brief Callback invoked from JS to get the audioLanguage property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_AudioLanguage(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.audioLanguage on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	std::string language = pAAMP->_aamp->GetAudioLanguage();
	LOG_INFO(pAAMP,"_aamp->GetCurrentAudioLanguage() %s",language.c_str());
	return aamp_CStringToJSValue(context, language.c_str());
}

/**
 * @brief Callback invoked from JS to get the currentDRM property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_CurrentDRM(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.currentDRM on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string drm = pAAMP->_aamp->GetDRM();
	LOG_INFO(pAAMP,"_aamp->GetDRM() %s",drm.c_str());
	return aamp_CStringToJSValue(context, drm.c_str());
}

/**
 * @brief Callback invoked from JS to get the timedMetadata property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef AAMP_getProperty_timedMetadata(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.timedMetadata on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (pAAMP->_aamp == NULL)
	{
                LOG_ERROR_EX("privAAMP not initialized");
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "AAMP.timedMetadata - initialization error");
		return JSValueMakeUndefined(context);
	}
	auto timedMetadata = pAAMP->_aamp->GetTimedMetadata();
	int32_t length = (int32_t)timedMetadata.size();

	JSValueRef* array = new JSValueRef[length];
	for (int32_t i = 0; i < length; i++)
	{
		TimedMetadata item = timedMetadata.at(i);
		JSObjectRef ref = aamp_CreateTimedMetadataJSObject(context, item._timeMS, item._name.c_str(), item._content.c_str(), item._id.c_str(), item._durationMS);
		array[i] = ref;
	}

	JSValueRef prop = JSObjectMakeArray(context, length, array, NULL);
	SAFE_DELETE_ARRAY(array);

	return prop;
}

/**
 * @brief Callback invoked from JS to set the stallErrorCode property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_stallErrorCode(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	int errorCode;
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.stallErrorCode on instances of AAMP");
		return false;
	}
	errorCode = (int)JSValueToNumber(context, value, exception);
        LOG_WARN(pAAMP,"_aamp->SetStallErrorCode context=%p  value=%d exception=%p ",context, errorCode, exception);
	pAAMP->_aamp->SetStallErrorCode(errorCode);
	return true;
}

/**
 * @brief Callback invoked from JS to set the stallTimeout property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_stallTimeout(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	int timeoutMS;
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.stallTimeout on instances of AAMP");
		return false;
	}
	timeoutMS = (int)JSValueToNumber(context, value, exception);
        LOG_WARN(pAAMP,"_aamp->SetStallTimeout context=%p  value=%d exception=%p",context, timeoutMS, exception);
	pAAMP->_aamp->SetStallTimeout(timeoutMS);
	return true;
}

/**
 * @brief Callback invoked from JS to set the reportInterval property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_reportInterval(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	int reportInterval;
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.reportInterval on instances of AAMP");
		return false;
	}
	reportInterval = (int)JSValueToNumber(context, value, exception);
        LOG_WARN(pAAMP,"_aamp->SetReportInterval context=%p  value=%d exception=%p ",context, reportInterval, exception);
	pAAMP->_aamp->SetReportInterval(reportInterval);
	return true;
}

/**
 * @brief Callback invoked from JS to set the enableNativeCC property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_enableNativeCC(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	bool enableNativeCC;
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.reportInterval on instances of AAMP");
		return false;
	}
	enableNativeCC = (bool)JSValueToBoolean(context, value);
        LOG_WARN(pAAMP,"_aamp->SetNativeCCRendering context=%p  value=%d ",context, enableNativeCC);
	pAAMP->_aamp->SetNativeCCRendering(enableNativeCC);
	return true;
}

/**
 * @brief Callback invoked from JS to set the preferred CEA format property value
 * @param[in] context JS exception context
 * @param[in] thisObject JSObject on which to set the property's value
 * @param[in] propertyName JSString containing the name of the property to set
 * @param[in] value JSValue to use as the property's value
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval true if the property was set, otherwise false
 */
static bool AAMP_setProperty_preferredCEAFormat(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef value, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	int preferredCEAFormat;
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.reportInterval on instances of AAMP");
		return false;
	}
	preferredCEAFormat = (int)JSValueToNumber(context, value, exception);
	return true;
}

/**
 * @brief Array containing the AAMP's statically declared value properties
 */
static const JSStaticValue AAMP_static_values[] =
{
	{"closedCaptionEnabled", AAMP_getProperty_closedCaptionEnabled, AAMP_setProperty_closedCaptionEnabled, kJSPropertyAttributeDontDelete },
	{"initialBufferTime", AAMP_getProperty_initialBufferTime, AAMP_setProperty_initialBufferTime, kJSPropertyAttributeDontDelete },
	{"trickPlayEnabled", AAMP_getProperty_trickPlayEnabled, AAMP_setProperty_trickPlayEnabled, kJSPropertyAttributeDontDelete },
	{"EventType", AAMP_getProperty_EventType, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"mediaType", AAMP_getProperty_MediaType, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"version", AAMP_getProperty_Version, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"audioLanguage", AAMP_getProperty_AudioLanguage, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"currentDRM", AAMP_getProperty_CurrentDRM, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"timedMetadata", AAMP_getProperty_timedMetadata, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{"stallErrorCode", NULL, AAMP_setProperty_stallErrorCode, kJSPropertyAttributeDontDelete },
	{"stallTimeout", NULL, AAMP_setProperty_stallTimeout, kJSPropertyAttributeDontDelete },
	{"reportInterval", NULL, AAMP_setProperty_reportInterval, kJSPropertyAttributeDontDelete },
	{"enableNativeCC", NULL, AAMP_setProperty_enableNativeCC, kJSPropertyAttributeDontDelete },
	{"preferredCEAFormat", NULL, AAMP_setProperty_preferredCEAFormat, kJSPropertyAttributeDontDelete },
	{NULL, NULL, NULL, 0}
};

/**
 * @brief Array containing the Event's statically declared functions
 */
static const JSStaticFunction Event_staticfunctions[] =
{
	{ NULL, NULL, 0 }
};

/**
 * @brief Callback invoked from JS when an object of Event is first created
 * @param[in] ctx JS execution context
 * @param[in] thisObject JSObject being created
 */
static void Event_init(JSContextRef ctx, JSObjectRef thisObject)
{
	//LOG_TRACE("Enter");
}

/**
 * @brief Callback invoked when an object of Event is finalized
 * @param[in] thisObject JSObject being finalized
 */
static void Event_finalize(JSObjectRef thisObject)
{ //noisy - large (>400) burst of logging seen during garbage collection
	JSObjectSetPrivate(thisObject, NULL);
}

static JSClassRef Event_class_ref();

/**
 * @brief callback invoked when Event is used along with 'new'
 * @param[in] ctx JS execution context
 * @param[in] constructor JSObject that is the constructor being called
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSObject that is the constructor's return value
 */
static JSObjectRef Event_constructor(JSContextRef ctx, JSObjectRef constructor, size_t argumentCount, const JSValueRef arguments[], JSValueRef* exception)
{
	//LOG_TRACE("Enter");
	return JSObjectMake(ctx, Event_class_ref(), NULL);
}

/**
 * @brief Structure contains properties and callbacks of Event object
 */
static const JSClassDefinition Event_object_def =
{
	0,
	kJSClassAttributeNone,
	"__Event__AAMP",
	NULL,
	NULL,
	Event_staticfunctions,
	Event_init,
	Event_finalize,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	Event_constructor,
	NULL,
	NULL
};

/**
 * @brief Creates a JavaScript class of Event for use with JSObjectMake
 * @retval singleton instance of JavaScript class created
 */
static JSClassRef Event_class_ref() {
	static JSClassRef _classRef = NULL;
	if (!_classRef) {
		_classRef = JSClassCreate(&Event_object_def);
	}
	return _classRef;
}

/**
 * @class AAMP_JSListener
 * @brief Event listener impl for AAMP events
 */
class AAMP_JSListener : public AAMPEventObjectListener
{
public:
	static void AddEventListener(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback);

	static void RemoveEventListener(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback);

	/**
	 * @brief AAMP_JSListener Constructor
     * @param[in] aamp instance of AAMP_JS
     * @param[in] type event type
     * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback)
		: _aamp(aamp)
		, _type(type)
		, _jsCallback(jsCallback)
		, _pNext(NULL)
	{
                LOG_TRACE("ctx=%p, type=%d, jsCallback=%p", _aamp->_ctx, _type, _jsCallback);
		JSValueProtect(_aamp->_ctx, _jsCallback);
	}

	/**
	 * @brief AAMP_JSListener Destructor
	 */
	virtual ~AAMP_JSListener()
	{
		LOG_TRACE("ctx=%p, type=%d, jsCallback=%p", _aamp->_ctx, _type, _jsCallback);
		JSValueUnprotect(_aamp->_ctx, _jsCallback);
	}

	/**
	 * @brief AAMP_JSListener Copy Constructor
	 */
	AAMP_JSListener(const AAMP_JSListener&) = delete;

	/**
	 * @brief AAMP_JSListener Assignment operator overloading
	 */
	AAMP_JSListener& operator=(const AAMP_JSListener&) = delete;

	/**
	 * @brief Dispatch JS event for the corresponding AAMP event
	 * @param[in] e AAMP event object
	 */
	void Event(const AAMPEventPtr &e)
	{
		AAMPEventType evtType = e->getType();
		if(evtType != AAMP_EVENT_PROGRESS && evtType != AAMP_EVENT_AD_PLACEMENT_PROGRESS) {//log all events except progress which spams
			LOG_WARN( _aamp,"ctx=%p, type=%d, jsCallback=%p", _aamp?_aamp->_ctx:NULL, evtType, _jsCallback);
		}

		JSObjectRef eventObj = JSObjectMake(_aamp->_ctx, Event_class_ref(), NULL);
		if (eventObj) {
			JSGlobalContextRef ctx = _aamp->_ctx;
			JSValueProtect(ctx, eventObj);
			JSStringRef name = JSStringCreateWithUTF8CString("type");
			JSObjectSetProperty(ctx, eventObj, name, JSValueMakeNumber(ctx, evtType), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
			setEventProperties(e, ctx, eventObj);
			JSValueRef args[1] = { eventObj };
			if (evtType == AAMP_EVENT_AD_RESOLVED)
			{
				if (_aamp->_promiseCallback != NULL)
				{
					JSObjectCallAsFunction(ctx, _aamp->_promiseCallback, NULL, 1, args, NULL);
				}
				else
				{
                                        LOG_WARN( _aamp,"No promise callback registered ctx=%p, jsCallback=%p", ctx, _aamp->_promiseCallback);

				}
			}
			else
			{
				JSObjectCallAsFunction(ctx, _jsCallback, NULL, 1, args, NULL);
			}
			JSValueUnprotect(ctx, eventObj);
		}
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	virtual void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
	}

public:
	AAMP_JS*			_aamp;
	AAMPEventType		_type;
	JSObjectRef			_jsCallback;
	std::shared_ptr<AAMP_JSListener>	_pNext;
};

/**
 * @class AAMP_JSListener_Progress
 * @brief Event listener impl for REPORT_PROGRESS AAMP event
 */
class AAMP_JSListener_Progress : public AAMP_JSListener
{
public:
	/**
	 * @brief AAMP_JSListener_Progress Constructor
     	 * @param[in] aamp instance of AAMP_JS
     	 * @param[in] type event type
    	 * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_Progress(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		ProgressEventPtr evt = std::dynamic_pointer_cast<ProgressEvent>(e);

		JSStringRef name;

		name = JSStringCreateWithUTF8CString("durationMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("positionMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("playbackSpeed");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getSpeed()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("startMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getStart()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("endMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getEnd()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("currentPTS");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getPTS()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("videoBufferedMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getVideoBufferedDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("audioBufferedMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getAudioBufferedDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("timecode");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, evt->getSEITimeCode()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("liveLatency");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getLiveLatency()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("profileBandwidth");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getProfileBandwidth()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("networkBandwidth");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getNetworkBandwidth()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("currentPlayRate");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getCurrentPlayRate()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_BitRateChanged
 * @brief Event listener impl for BITRATE_CHANGED AAMP event
 */
class AAMP_JSListener_BitRateChanged : public AAMP_JSListener
{
public:
	/**
	 * @brief AAMP_JSListener_BitRateChanged Constructor
     	 * @param[in] aamp instance of AAMP_JS
    	 * @param[in] type event type
    	 * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_BitRateChanged(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		BitrateChangeEventPtr evt = std::dynamic_pointer_cast<BitrateChangeEvent>(e);

		JSStringRef name;
		name = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getTime()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("bitRate");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getBitrate()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("description");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, evt->getDescription().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("width");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getWidth()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("height");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getHeight()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
		
		name = JSStringCreateWithUTF8CString("framerate");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getFrameRate()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("position");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		name = JSStringCreateWithUTF8CString("cappedProfile");
                JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getCappedProfileStatus()), kJSPropertyAttributeReadOnly, NULL);

		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("displayWidth");
                JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getDisplayWidth()), kJSPropertyAttributeReadOnly, NULL);

                JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("displayHeight");
                JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getDisplayHeight()), kJSPropertyAttributeReadOnly, NULL);

                JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_SpeedChanged
 * @brief Event listener impl for SPEED_CHANGED AAMP event
 */
class AAMP_JSListener_SpeedChanged : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_SpeedChanged Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_SpeedChanged(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		SpeedChangedEventPtr evt = std::dynamic_pointer_cast<SpeedChangedEvent>(e);

		JSStringRef name;

		name = JSStringCreateWithUTF8CString("speed");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getRate()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("reason");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, "unknown"), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_TuneFailed
 * @brief Event listener impl for TUNE_FAILED AAMP event
 */
class AAMP_JSListener_TuneFailed : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_TuneFailed Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_TuneFailed(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		MediaErrorEventPtr evt = std::dynamic_pointer_cast<MediaErrorEvent>(e);
		int code = evt->getCode();
		int subCode = evt->getSubCode();
		const char* description = evt->getDescription().c_str();

		JSStringRef name = JSStringCreateWithUTF8CString("code");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, code), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("subCode");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, subCode), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("description");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, description), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("shouldRetry");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeBoolean(context, evt->shouldRetry()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
		
		if(-1 != evt->getClass()) //Only send verbose error for secclient/secmanager DRM failures
		{
			name = JSStringCreateWithUTF8CString("class");
			JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getClass()), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
			
			name = JSStringCreateWithUTF8CString("reason");
			JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getReason()), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
			
			name = JSStringCreateWithUTF8CString("businessStatus");
			JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getBusinessStatus()), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
		}
		if(!evt->getResponseData().empty())
		{
			name = JSStringCreateWithUTF8CString("responseData");
			JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, evt->getResponseData().c_str()), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
		}
	}
};

/**
 * @class AAMP_JSListener_DRMMetadata
 * @brief Class handles JS Listener for DRM meta data operation
 */
class AAMP_JSListener_DRMMetadata : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_DRMMetadata Constructor
         * @param aamp instance of Aamp_JS
         * @param type AampEvent type
         * @param jsCallback callback to be registered as listener
         */
        AAMP_JSListener_DRMMetadata(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
        {
        }

        /**
         * @brief set the aamp event properties
         * @param e Aamp Event pointer
         * @param context JS execution context
         * @param eventObj JS object reference
         * @retval None
         */
        void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
        {
		DrmMetaDataEventPtr evt = std::dynamic_pointer_cast<DrmMetaDataEvent>(e);
		JSStringRef name;

		int code = evt->getAccessStatusValue();
		const char* description = evt->getAccessStatus().c_str();
		const char* networkMetric = evt->getNetworkMetricData().c_str();

		LOG_WARN_EX("AAMP_JSListener_DRMMetadata code %d Description %s", code, description);
		LOG_TRACE("AAMP_JSListener_DRMMetadata NetworkMetric %s", networkMetric);

		name = JSStringCreateWithUTF8CString("code");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, code), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("description");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, description), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("networkMetrics");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, networkMetric), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		const std::vector<std::string> &headerVec = evt->getHeaderResponses();
		if(!headerVec.empty())
		{
			int count = (int)headerVec.size();
			JSValueRef* array = new JSValueRef[count];
			for (int32_t i = 0; i < count; i++)
			{
				JSValueRef respHeader = aamp_CStringToJSValue(context, headerVec[i].c_str());
				array[i] = respHeader;
			}
			JSValueRef prop = JSObjectMakeArray(context, count, array, NULL);
			SAFE_DELETE_ARRAY(array);
			name = JSStringCreateWithUTF8CString("headers");
			JSObjectSetProperty(context, eventObj, name, prop, kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
		}
		const char *pBodyResponse = evt->getBodyResponse().c_str();
		if( NULL != pBodyResponse )
		{
			JSObjectRef bodyResponseObj = aamp_CreateBodyResponseJSObject(context, pBodyResponse);
			if( bodyResponseObj )
			{
				JSValueProtect(context, bodyResponseObj);
				name = JSStringCreateWithUTF8CString("body");
				JSObjectSetProperty(context, eventObj, name, bodyResponseObj, kJSPropertyAttributeReadOnly, NULL);
				JSStringRelease(name);
				JSValueUnprotect(context, bodyResponseObj);
			}
		}
    }
};

/**
 * @class AAMP_JSListener_AnomalyReport
 * @brief AAMP_JSListener_AnomalyReport to receive anomaly report
 */
class AAMP_JSListener_AnomalyReport : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_DRMMetadata Constructor
         * @param aamp  Aamp_JS
         * @param type AampEvent type
         * @param jsCallback callback to be registered as listener
         */
        AAMP_JSListener_AnomalyReport(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
        {
        }

        /**
         * @brief
         * @param e Aamp Event pointer
         * @param context JS execution context
         * @param eventObj JS object reference
         * @retval void
         */
        void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
        {
		AnomalyReportEventPtr evt = std::dynamic_pointer_cast<AnomalyReportEvent>(e);
		JSStringRef name;

		int severity = evt->getSeverity();
		const char* description = evt->getMessage().c_str();

                LOG_WARN_EX("AAMP_JSListener_AnomalyReport severity %d Description %s",severity,description);
		name = JSStringCreateWithUTF8CString("severity");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, severity), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("description");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, description), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
        }
};

/**
 * @class AAMP_JSListener_MediaWarning
 * @brief AAMP_JSListener_MediaWarning to receive non-fatal playback warnings
 */
class AAMP_JSListener_MediaWarning : public AAMP_JSListener
{
public:
	/**
	 * @brief AAMP_JSListener_MediaWarning Constructor
	 * @param aamp  Aamp_JS
	 * @param type AampEvent type
	 * @param jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_MediaWarning(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param e Aamp Event pointer
	 * @param context JS execution context
	 * @param eventObj JS object reference
	 * @retval void
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		MediaWarningEventPtr evt = std::dynamic_pointer_cast<MediaWarningEvent>(e);
		int code = evt->getCode();
		int subCode = evt->getSubCode();
		const char* description = evt->getDescription().c_str();

		JSStringRef name = JSStringCreateWithUTF8CString("code");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, code), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("subCode");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, subCode), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("description");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, description), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_MetricsData 
 * @brief AAMP_JSListener_MetricsData to receive aamp metrics
 */
class AAMP_JSListener_MetricsData : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_DRMMetadata Constructor
         * @param aamp instance of AAMP_JS
         * @param type AampEvent type
         * @param jsCallback callback to be registered as listener
         */
	AAMP_JSListener_MetricsData(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
        {
        }

        /**
         * @brief Set the Aamp Event properties
         * @param e Aamp Event pointer
         * @param context JS execution context
         * @param eventObj JS event object
         * @retval None
         */
        void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
        {
		MetricsDataEventPtr evt = std::dynamic_pointer_cast<MetricsDataEvent>(e);
		JSStringRef strJSObj;

		strJSObj = JSStringCreateWithUTF8CString("metricType");
		JSObjectSetProperty(context, eventObj, strJSObj, JSValueMakeNumber(context, evt->getMetricsDataType()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(strJSObj);

		strJSObj = JSStringCreateWithUTF8CString("traceID");
		JSObjectSetProperty(context, eventObj, strJSObj, aamp_CStringToJSValue(context, evt->getMetricUUID().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(strJSObj);

		strJSObj = JSStringCreateWithUTF8CString("metricData");
		JSObjectSetProperty(context, eventObj, strJSObj, aamp_CStringToJSValue(context, evt->getMetricsData().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(strJSObj);
        }
};

/**
 * @class AAMP_JSListener_CCHandleReceived
 * @brief Event listener impl for CC_HANDLE_RECEIVED AAMP event
 */
class AAMP_JSListener_CCHandleReceived : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_CCHandleReceived Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_CCHandleReceived(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		CCHandleEventPtr evt = std::dynamic_pointer_cast<CCHandleEvent>(e);
		JSStringRef name;

		name = JSStringCreateWithUTF8CString("decoderHandle");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getCCHandle()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_VideoMetadata
 * @brief Event listener impl for VIDEO_METADATA AAMP event
 */
class AAMP_JSListener_VideoMetadata : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_VideoMetadata Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_VideoMetadata(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		MediaMetadataEventPtr evt = std::dynamic_pointer_cast<MediaMetadataEvent>(e);

		JSStringRef name;
		name = JSStringCreateWithUTF8CString("durationMiliseconds"); // FIXME
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		int count = evt->getLanguagesCount();
		const std::vector<std::string> &langVect = evt->getLanguages();
		JSValueRef* array = new JSValueRef[count];
		for (int32_t i = 0; i < count; i++)
		{
			JSValueRef lang = aamp_CStringToJSValue(context, langVect[i].c_str());
			array[i] = lang;
			//JSValueRelease(lang);
		}
		JSValueRef prop = JSObjectMakeArray(context, count, array, NULL);
		SAFE_DELETE_ARRAY(array);

		name = JSStringCreateWithUTF8CString("languages");
		JSObjectSetProperty(context, eventObj, name, prop, kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		count = evt->getBitratesCount();
		const std::vector<long> &bitrateVect = evt->getBitrates();
		array = new JSValueRef[count];
		for (int32_t i = 0; i < count; i++)
		{
			array[i] = JSValueMakeNumber(context, bitrateVect[i]);
		}
		prop = JSObjectMakeArray(context, count, array, NULL);
		SAFE_DELETE_ARRAY(array);

		name = JSStringCreateWithUTF8CString("bitrates");
		JSObjectSetProperty(context, eventObj, name, prop, kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		count = evt->getSupportedSpeedCount();
		const std::vector<float> &speedVect = evt->getSupportedSpeeds();
		array = new JSValueRef[count];
		for (int32_t i = 0; i < count; i++)
		{
			array[i] = JSValueMakeNumber(context, speedVect[i]);
		}
		prop = JSObjectMakeArray(context, count, array, NULL);
		SAFE_DELETE_ARRAY(array);

		name = JSStringCreateWithUTF8CString("playbackSpeeds");
		JSObjectSetProperty(context, eventObj, name, prop, kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("width");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getWidth()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("height");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getHeight()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("hasDrm");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeBoolean(context, evt->hasDrm()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		name = JSStringCreateWithUTF8CString("url");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, evt->getUrl().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);


		name = JSStringCreateWithUTF8CString("producerReferenceClockOffset");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, evt->getProducerReferenceClockOffset()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_BulkTimedMetadata
 * @brief Event listener impl for BULK_TIMED_METADATA AAMP event
 */
class AAMP_JSListener_BulkTimedMetadata : public AAMP_JSListener
{
public:
       /**
        * @brief AAMP_JSListener_TimedMetadata Constructor
        * @param[in] aamp instance of AAMP_JS
        * @param[in] type event type
        * @param[in] jsCallback callback to be registered as listener
        */
	AAMP_JSListener_BulkTimedMetadata(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		BulkTimedMetadataEventPtr evt = std::dynamic_pointer_cast<BulkTimedMetadataEvent>(e);
		JSStringRef name = JSStringCreateWithUTF8CString("timedMetadatas");
		JSObjectSetProperty(context, eventObj, name, aamp_CStringToJSValue(context, evt->getContent().c_str()),  kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_TimedMetadata
 * @brief Event listener impl for TIMED_METADATA AAMP event
 */
class AAMP_JSListener_TimedMetadata : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_TimedMetadata Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_TimedMetadata(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		TimedMetadataEventPtr evt = std::dynamic_pointer_cast<TimedMetadataEvent>(e);

		JSObjectRef timedMetadata = aamp_CreateTimedMetadataJSObject(context, evt->getTime(), evt->getName().c_str(), evt->getContent().c_str(), evt->getId().c_str(), evt->getDuration());
        	if (timedMetadata) {
                	JSValueProtect(context, timedMetadata);
			JSStringRef name = JSStringCreateWithUTF8CString("timedMetadata");
			JSObjectSetProperty(context, eventObj, name, timedMetadata, kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
        		JSValueUnprotect(context, timedMetadata);
		}
	}
};

/**
 * @class AAMP_JSListener_ContentGap
 * @brief Event listener impl for AAMP_EVENT_CONTENT_GAP event.
 */
class AAMP_JSListener_ContentGap : public AAMP_JSListener
{
public:
	/**
	 * @brief AAMP_JSListener_ContentGap Constructor
	 * @param[in] aamp instance of AAMP_JS
	 * @param[in] type event type
	 * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_ContentGap(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		ContentGapEventPtr evt = std::dynamic_pointer_cast<ContentGapEvent>(e);
		JSStringRef name;

		double time = evt->getTime();
		double durationMs = evt->getDuration();

		name = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, std::round(time)), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);

		if (durationMs >= 0)
		{
			name = JSStringCreateWithUTF8CString("duration");
			JSObjectSetProperty(context, eventObj, name, JSValueMakeNumber(context, (int)durationMs), kJSPropertyAttributeReadOnly, NULL);
			JSStringRelease(name);
		}
	}
};

/**
 * @class AAMP_JSListener_StatusChanged
 * @brief Event listener for STATUS_CHANGED AAMP event
 */
class AAMP_JSListener_StatusChanged : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_StatusChanged Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_StatusChanged(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		StateChangedEventPtr evt = std::dynamic_pointer_cast<StateChangedEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("state");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getState()), kJSPropertyAttributeReadOnly, NULL);
                JSStringRelease(prop);

	}
};

/**
 * @class AAMP_JSListener_SpeedsChanged
 * @brief Event listener impl for SPEEDS_CHANGED AAMP event
 */
class AAMP_JSListener_SpeedsChanged : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_SpeedsChanged Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_SpeedsChanged(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		SupportedSpeedsChangedEventPtr evt = std::dynamic_pointer_cast<SupportedSpeedsChangedEvent>(e);

		int count = evt->getSupportedSpeedCount();
		const std::vector<float> &speedVect = evt->getSupportedSpeeds();
		JSValueRef* array = new JSValueRef[count];
		for (int32_t i = 0; i < count; i++)
		{
			array[i] = JSValueMakeNumber(context, speedVect[i]);
		}
		JSValueRef prop = JSObjectMakeArray(context, count, array, NULL);
		SAFE_DELETE_ARRAY(array);

		JSStringRef name = JSStringCreateWithUTF8CString("playbackSpeeds");
		JSObjectSetProperty(context, eventObj, name, prop, kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(name);
	}
};

/**
 * @class AAMP_JSListener_AdResolved
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdResolved : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_AdResolved Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_AdResolved(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdResolvedEventPtr evt = std::dynamic_pointer_cast<AdResolvedEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("resolvedStatus");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeBoolean(context, evt->getResolveStatus()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("placementId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("placementStartTime");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getStart()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("placementDuration");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("errorCode");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getErrorCode().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("errorDescription");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getErrorDescription().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdReservationStart
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdReservationStart : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_AdReservationStart Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_AdReservationStart(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdReservationEventPtr evt = std::dynamic_pointer_cast<AdReservationEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adbreakId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdBreakId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdReservationEnd
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdReservationEnd : public AAMP_JSListener
{
public:

       /**
        * @brief AAMP_JSListener_AdReservationEnd Constructor
        * @param[in] aamp instance of AAMP_JS
        * @param[in] type event type
        * @param[in] jsCallback callback to be registered as listener
        */
	AAMP_JSListener_AdReservationEnd(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdReservationEventPtr evt = std::dynamic_pointer_cast<AdReservationEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adbreakId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdBreakId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("reason");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getReason().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdPlacementStart
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdPlacementStart : public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_AdPlacementStart Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_AdPlacementStart(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdPlacementEventPtr evt = std::dynamic_pointer_cast<AdPlacementEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdPlacementEnd
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdPlacementEnd : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_AdPlacementEnd Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_AdPlacementEnd(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdPlacementEventPtr evt = std::dynamic_pointer_cast<AdPlacementEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdProgress
 * @brief Event listener impl for REPORT_AD_PROGRESS AAMP event
 */
class AAMP_JSListener_AdProgress : public AAMP_JSListener
{
public:

	/**
	 * @brief AAMP_JSListener_AdProgress Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_AdProgress(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 *
	 * @param[in] e         AAMP event object
	 * @param[in] context   JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdPlacementEventPtr evt = std::dynamic_pointer_cast<AdPlacementEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_AdPlacementEror
 * @brief Event listener impl for AD_RESOLVED AAMP event
 */
class AAMP_JSListener_AdPlacementEror : public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_AdPlacementEror Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_AdPlacementEror(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		AdPlacementEventPtr evt = std::dynamic_pointer_cast<AdPlacementEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("adId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getAdId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("time");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getPosition()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("error");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getErrorCode()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_VodAdBreakOpportunity
 * @brief Event listener for AAMP_EVENT_VOD_ADBREAK_OPPORTUNITY
 */
class AAMP_JSListener_VodAdBreakOpportunity : public AAMP_JSListener
{
public:
	AAMP_JSListener_VodAdBreakOpportunity(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		VodAdBreakOpportunityEventPtr evt = std::dynamic_pointer_cast<VodAdBreakOpportunityEvent>(e);

		JSStringRef prop;

		prop = JSStringCreateWithUTF8CString("breakId");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getBreakId().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("insertionPointSec");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getInsertionPointSec()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("breakDurationSec");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getBreakDurationSec()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("breakType");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getBreakType().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_BufferingChanged
 * @brief Event listener impl for (AAMP_EVENT_BUFFER_UNDERFLOW) AAMP event
 */
class AAMP_JSListener_BufferingChanged: public AAMP_JSListener
{
public:

        /**
         * @brief AAMP_JSListener_BufferingChanged Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_BufferingChanged(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		BufferingChangedEventPtr evt = std::dynamic_pointer_cast<BufferingChangedEvent>(e);
		JSStringRef prop;

		/* e.data.bufferingChanged.buffering buffering started(underflow ended) = true, buffering end(underflow started) = false*/
		prop = JSStringCreateWithUTF8CString("status");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeBoolean(context, evt->buffering()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_Id3Metadata
 * @brief Event listener impl for (AAMP_JSListener_Id3Metadata) AAMP event
 */
class AAMP_JSListener_Id3Metadata: public AAMP_JSListener
{
public:
        /**
         * @brief AAMP_JSListener_Id3Metadata Constructor
         * @param[in] aamp instance of AAMP_JS
         * @param[in] type event type
         * @param[in] jsCallback callback to be registered as listener
         */
	AAMP_JSListener_Id3Metadata(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		ID3MetadataEventPtr evt = std::dynamic_pointer_cast<ID3MetadataEvent>(e);
		std::vector<uint8_t> data = evt->getMetadata();
		int len = evt->getMetadataSize();
		JSStringRef prop;

		JSValueRef* array = new JSValueRef[len];
		for (int32_t i = 0; i < len; i++)
		{
			array[i] = JSValueMakeNumber(context, data[i]);
		}

		prop = JSStringCreateWithUTF8CString("data");
		JSObjectSetProperty(context, eventObj, prop, JSObjectMakeArray(context, len, array, NULL), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
		SAFE_DELETE_ARRAY(array);

		prop = JSStringCreateWithUTF8CString("length");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, len), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_DrmMessage
 * @brief Event listener impl for (AAMP_EVENT_DRM_MESSAGE) AAMP event
 */
class AAMP_JSListener_DrmMessage : public AAMP_JSListener
{
public:
	/**
	* @brief AAMP_JSListener_DrmMessage Constructor
	* @param[in] aamp instance of AAMP_JS
	* @param[in] type event type
	* @param[in] jsCallback callback to be registered as listener
	*/
	AAMP_JSListener_DrmMessage(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	* @brief Set JS event properties
	* @param[in] e AAMP event object
	* @param[in] context JS execution context
	* @param[out] eventObj JS event object
	*/
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		DrmMessageEventPtr evt = std::dynamic_pointer_cast<DrmMessageEvent>(e);
		JSStringRef prop;
		prop = JSStringCreateWithUTF8CString("data");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getMessage().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_ContentProtectionData
 * @brief Event listener impl for (AAMP_EVENT_CONTENT_PROTECTION_DATA_UPDATE) AAMP event
 */
class AAMP_JSListener_ContentProtectionData : public AAMP_JSListener
{
public:

	/**
	 * @brief AAMP_JSListener_ContentProtectionData Constructor
	 * @param[in] aamp instance of AAMP_JS
	 * @param[in] type event type
	 * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_ContentProtectionData(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		ContentProtectionDataEventPtr evt = std::dynamic_pointer_cast<ContentProtectionDataEvent>(e);
		std::vector<uint8_t> keyId = evt->getKeyID();
		int len = (int)keyId.size();
		JSStringRef prop;
		JSValueRef* array = new JSValueRef[len];
		for( int i = 0; i < len; i++ )
		{
			array[i] = JSValueMakeNumber(context, keyId[i]);
		}

		prop = JSStringCreateWithUTF8CString("keyID");
		JSObjectSetProperty(context, eventObj, prop, JSObjectMakeArray(context, len, array, NULL), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
		SAFE_DELETE_ARRAY(array);

		prop = JSStringCreateWithUTF8CString("streamType");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getStreamType().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

	}
};

/**
 * @class AAMP_JSListener_ManifestFileRefresh
 * @brief Event listener impl for (AAMP_EVENT_MANIFEST_REFRESH_NOTIFY) AAMP event
 */
class AAMP_JSListener_DashManifestRefreshNotify: public AAMP_JSListener
{
public:

	/**
     * @brief AAMP_JSListener_DashManifestRefreshNotify Constructor
     * @param[in] aamp instance of AAMP_JS
     * @param[in] type event type
     * @param[in] jsCallback callback to be registered as listener
     */
    AAMP_JSListener_DashManifestRefreshNotify(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
    {
    }

    /**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
     * @param[in] context JS execution context
     * @param[out] eventObj JS event object
     */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		ManifestRefreshEventPtr evt = std::dynamic_pointer_cast<ManifestRefreshEvent>(e);
		JSStringRef prop;
		prop = JSStringCreateWithUTF8CString("manifestDuration");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getManifestDuration()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
		
		prop = JSStringCreateWithUTF8CString("manifestPublishedTime");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getManifestPublishedTime()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
		
		prop = JSStringCreateWithUTF8CString("noOfPeriods");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getNoOfPeriods()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("manifestType");
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, evt->getManifestType().c_str()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_TuneMetricData
 * @brief Event listener impl for provide tune timemetric data AAMP event
 */
class AAMP_JSListener_TuneMetricData: public AAMP_JSListener
{
public:

	/**
	 * @brief AAMP_JSListener_TuneMetricData Constructor
	 * @param[in] aamp instance of AAMP_JS
	 * @param[in] type event type
	 * @param[in] jsCallback callback to be registered as listener
	 */
	AAMP_JSListener_TuneMetricData(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	 * @brief Set JS event properties
	 * @param[in] e AAMP event object
	 * @param[in] context JS execution context
	 * @param[out] eventObj JS event object
	 */
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		TuneTimeMetricsEventPtr evt = std::dynamic_pointer_cast<TuneTimeMetricsEvent>(e);
		JSStringRef prop;
		const char* tuneMetricData = evt->getTuneMetricsData().c_str();
		prop = JSStringCreateWithUTF8CString("tuneMetricsData");

		LOG_TRACE("AAMP_JSListener_TuneMetricData Tunemetric data %s", tuneMetricData);
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, tuneMetricData), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);
	}
};

/**
 * @class AAMP_JSListener_MonitorAVStatus
 * @brief Event listener impl for provide monitorAVStatus AAMP event
 */
class AAMP_JSListener_MonitorAVStatus : public AAMP_JSListener
{
public:
	/**
	* @brief AAMP_JSListener_MonitorAVStatus Constructor
	* @param[in] aamp instance of AAMP_JS
	* @param[in] type event type
	* @param[in] jsCallback callback to be registered as listener
	*/
	AAMP_JSListener_MonitorAVStatus(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback) : AAMP_JSListener(aamp, type, jsCallback)
	{
	}

	/**
	* @brief Set JS event properties
	* @param[in] e AAMP event object
	* @param[in] context JS execution context
	* @param[out] eventObj JS event object
	*/
	void setEventProperties(const AAMPEventPtr& e, JSContextRef context, JSObjectRef eventObj)
	{
		MonitorAVStatusEventPtr evt = std::dynamic_pointer_cast<MonitorAVStatusEvent>(e);
		JSStringRef prop;
		const char* monitorAVStatus = evt->getMonitorAVStatus().c_str();
		prop = JSStringCreateWithUTF8CString("currentState");
		LOG_TRACE("AAMP_Listener_MonitorAVStatus MonitorAVStatus data %s", monitorAVStatus);
		JSObjectSetProperty(context, eventObj, prop, aamp_CStringToJSValue(context, monitorAVStatus), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("videoPosMs");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getVideoPositionMS()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("audioPosMs");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getAudioPositionMS()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("timeInStateMs");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getTimeInStateMS()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

		prop = JSStringCreateWithUTF8CString("droppedFrames");
		JSObjectSetProperty(context, eventObj, prop, JSValueMakeNumber(context, evt->getDroppedFrames()), kJSPropertyAttributeReadOnly, NULL);
		JSStringRelease(prop);

	}
};
/**
 * @brief Callback invoked from JS to add an event listener for a particular event
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_addEventListener(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.addEventListener on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount >= 2)
	{
		JSObjectRef callbackObj = JSValueToObject(context, arguments[1], NULL);

		if (callbackObj != NULL && JSObjectIsFunction(context, callbackObj))
		{
			std::string type = aamp_JSValueToCString(context, arguments[0], NULL);
			AAMPEventType eventType = aamp_getEventTypeFromName(type);
			LOG_TRACE("eventType='%s', %d", type.c_str(), eventType);

			if ((eventType >= 0) && (eventType < AAMP_MAX_NUM_EVENTS))
			{
				AAMP_JSListener::AddEventListener(pAAMP, eventType, callbackObj);
			}
		}
		else
		{
			LOG_ERROR_EX("callbackObj=%p, JSObjectIsFunction(context, callbackObj) is NULL", callbackObj);
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.addEventListener' - parameter 2 is not a function");
		}
	}
	else
	{
		LOG_ERROR_EX("InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.addEventListener' - 2 arguments required.");
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Adds a JS function as listener for a particular event
 * @param[in] aamp jsObj instance of AAMP_JS
 * @param[in] type event type
 * @param[in] jsCallback callback to be registered as listener
 */
void AAMP_JSListener::AddEventListener(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback)
{
        LOG_TRACE("(%p, %d, %p)", aamp, type, jsCallback);

	std::shared_ptr<AAMP_JSListener> pListener = NULL;

	if(type == AAMP_EVENT_PROGRESS)
	{
		pListener = std::make_shared<AAMP_JSListener_Progress>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_SPEED_CHANGED)
	{
		pListener = std::make_shared<AAMP_JSListener_SpeedChanged>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_CC_HANDLE_RECEIVED)
	{
		pListener = std::make_shared<AAMP_JSListener_CCHandleReceived>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_MEDIA_METADATA)
	{
		pListener = std::make_shared<AAMP_JSListener_VideoMetadata>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_TUNE_FAILED)
	{
		pListener = std::make_shared<AAMP_JSListener_TuneFailed>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_BITRATE_CHANGED)
	{
		pListener = std::make_shared<AAMP_JSListener_BitRateChanged>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_BULK_TIMED_METADATA)
	{
		pListener = std::make_shared<AAMP_JSListener_BulkTimedMetadata>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_TIMED_METADATA)
	{
		pListener = std::make_shared<AAMP_JSListener_TimedMetadata>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_CONTENT_GAP)
	{
		pListener = std::make_shared<AAMP_JSListener_ContentGap>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_STATE_CHANGED)
	{
		pListener = std::make_shared<AAMP_JSListener_StatusChanged>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_SPEEDS_CHANGED)
	{
		pListener = std::make_shared<AAMP_JSListener_SpeedsChanged>(aamp, type, jsCallback);
	}
	else if (type == AAMP_EVENT_REPORT_ANOMALY)
	{
		pListener = std::make_shared<AAMP_JSListener_AnomalyReport>(aamp, type, jsCallback);
	}
	else if (type == AAMP_EVENT_REPORT_METRICS_DATA)
	{
		pListener = std::make_shared<AAMP_JSListener_MetricsData>(aamp, type, jsCallback);
	}
	else if (type == AAMP_EVENT_DRM_METADATA)
	{
		pListener = std::make_shared<AAMP_JSListener_DRMMetadata>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_RESOLVED)
	{
		pListener = std::make_shared<AAMP_JSListener_AdResolved>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_RESERVATION_START)
	{
		pListener = std::make_shared<AAMP_JSListener_AdReservationStart>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_RESERVATION_END)
	{
		pListener = std::make_shared<AAMP_JSListener_AdReservationEnd>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_PLACEMENT_START)
	{
		pListener = std::make_shared<AAMP_JSListener_AdPlacementStart>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_PLACEMENT_END)
	{
		pListener = std::make_shared<AAMP_JSListener_AdPlacementEnd>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_PLACEMENT_PROGRESS)
	{
		pListener = std::make_shared<AAMP_JSListener_AdProgress>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_AD_PLACEMENT_ERROR)
	{
		pListener = std::make_shared<AAMP_JSListener_AdPlacementEror>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_VOD_ADBREAK_OPPORTUNITY)
	{
		pListener = std::make_shared<AAMP_JSListener_VodAdBreakOpportunity>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_BUFFERING_CHANGED)
	{
		pListener = std::make_shared<AAMP_JSListener_BufferingChanged>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_ID3_METADATA)
	{
		pListener = std::make_shared<AAMP_JSListener_Id3Metadata>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_DRM_MESSAGE)
	{
		pListener = std::make_shared<AAMP_JSListener_DrmMessage>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_CONTENT_PROTECTION_DATA_UPDATE)
	{
		pListener = std::make_shared<AAMP_JSListener_ContentProtectionData>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_MANIFEST_REFRESH_NOTIFY)
	{
		pListener = std::make_shared<AAMP_JSListener_DashManifestRefreshNotify>(aamp, type, jsCallback);
	}
	else if(type == AAMP_EVENT_TUNE_TIME_METRICS)
	{
		pListener = std::make_shared<AAMP_JSListener_TuneMetricData>(aamp, type, jsCallback);
	}
	else if (type == AAMP_EVENT_MONITORAV_STATUS)
	{
		pListener = std::make_shared<AAMP_JSListener_MonitorAVStatus>(aamp, type, jsCallback);
	}
	else if (type == AAMP_EVENT_WARNING)
	{
		pListener = std::make_shared<AAMP_JSListener_MediaWarning>(aamp, type, jsCallback);
	}
	else
	{
		pListener = std::make_shared<AAMP_JSListener>(aamp, type, jsCallback);
	}

	pListener->_pNext = aamp->_listeners;
	aamp->_listeners = pListener;
	aamp->_aamp->AddEventListener(type, std::static_pointer_cast<EventListener>(pListener));
}

/**
 * @brief Callback invoked from JS to remove an event listener
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_removeEventListener(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.removeEventListener on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount >= 2)
	{
		JSObjectRef callbackObj = JSValueToObject(context, arguments[1], NULL);

		if ((callbackObj != NULL) && (JSObjectIsFunction(context, callbackObj)))
		{
			std::string type = aamp_JSValueToCString(context, arguments[0], NULL);
			AAMPEventType eventType = aamp_getEventTypeFromName(type);
			LOG_TRACE("eventType='%s', %d", type.c_str(), eventType);

			if ((eventType >= 0) && (eventType < AAMP_MAX_NUM_EVENTS))
			{

				AAMP_JSListener::RemoveEventListener(pAAMP, eventType, callbackObj);
			}
		}
		else
		{
			LOG_ERROR_EX("InvalidArgument: callbackObj=%p, JSObjectIsFunction(context, callbackObj) is NULL", callbackObj);
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.removeEventListener' - parameter 2 is not a function");
		}
	}
	else
	{
		LOG_ERROR_EX("InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.removeEventListener' - 2 arguments required.");
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Removes a JS listener for a particular event
 * @param[in] aamp instance of AAMP_JS
 * @param[in] type event type
 * @param[in] jsCallback callback to be removed as listener
 */
void AAMP_JSListener::RemoveEventListener(AAMP_JS* aamp, AAMPEventType type, JSObjectRef jsCallback)
{
        LOG_TRACE("(%p, %d, %p)", aamp, type, jsCallback);
	std::shared_ptr<AAMP_JSListener>* ppListener = &aamp->_listeners;
	while (*ppListener != NULL)
	{
		std::shared_ptr<AAMP_JSListener>& pListener = *ppListener;
		if ((pListener->_type == type) && (pListener->_jsCallback == jsCallback))
		{
			*ppListener = pListener->_pNext;
			LOG_WARN_EX(" type=%d,pListener= %p", type, pListener.get());
			aamp->_aamp->RemoveEventListener(type, std::static_pointer_cast<EventListener>(pListener));
			return;
		}
		ppListener = &pListener->_pNext;
	}
}

/**
 * @brief Callback invoked from JS to set AAMP object's properties
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setProperties(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        LOG_TRACE("Enter");
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get AAMP object's properties
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getProperties(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        LOG_TRACE("Enter");
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to start playback for requested URL
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_tune(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.tune on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	std::string contentTypeStr;
	const char* contentType = NULL;
	bool bFinalAttempt = false;
	bool bFirstAttempt = true;
	switch(argumentCount)
	{
		case 4:
			{
				bFinalAttempt = JSValueToBoolean(context, arguments[3]);
			}
		case 3:
			{
				bFirstAttempt = JSValueToBoolean(context, arguments[2]);
			}
		case 2:
			{
				contentTypeStr = aamp_JSValueToCString(context, arguments[1], exception);
				contentType = contentTypeStr.c_str();
			}
		case 1:
			{
				std::string url = aamp_JSValueToCString(context, arguments[0], exception);
				aamp_ApplyPageHttpHeaders(pAAMP->_aamp);
				{
					LOG_WARN(pAAMP," _aamp->Tune(%d, %s, %d, %d)", true, contentType, bFirstAttempt, bFinalAttempt);
					pAAMP->_aamp->Tune(url.c_str(), true, contentType, bFirstAttempt, bFinalAttempt);
				}
			}
			break;
		default:
                        LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1 to 4", argumentCount);
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.tune' - 1 argument required");
			break;
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to start playback for requested URL
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_load(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.load on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount == 1 || argumentCount == 2)
	{
		std::string contentTypeStr, strTraceIdStr, strAuthTokenStr;
		const char* contentType = NULL;
		const char* strTraceId = NULL;
		const char* strAuthToken = NULL;
		bool bFinalAttempt = false;
		bool bFirstAttempt = true;
		if (argumentCount == 2 && JSValueIsObject(context, arguments[1]))
		{
			JSObjectRef argument = JSValueToObject(context, arguments[1], NULL);
			JSStringRef paramName = JSStringCreateWithUTF8CString("contentType");
			JSValueRef paramValue = JSObjectGetProperty(context, argument, paramName, NULL);
			if (JSValueIsString(context, paramValue))
			{
				contentTypeStr = aamp_JSValueToCString(context, paramValue, NULL);
				contentType = contentTypeStr.c_str();
			}
			JSStringRelease(paramName);

			paramName = JSStringCreateWithUTF8CString("traceId");
			paramValue = JSObjectGetProperty(context, argument, paramName, NULL);
			if (JSValueIsString(context, paramValue))
			{
				strTraceIdStr = aamp_JSValueToCString(context, paramValue, NULL);
				strTraceId = strTraceIdStr.c_str();
			}
			JSStringRelease(paramName);

			paramName = JSStringCreateWithUTF8CString("isInitialAttempt");
			paramValue = JSObjectGetProperty(context, argument, paramName, NULL);
			if (JSValueIsBoolean(context, paramValue))
			{
				bFirstAttempt = JSValueToBoolean(context, paramValue);
			}
			JSStringRelease(paramName);

			paramName = JSStringCreateWithUTF8CString("isFinalAttempt");
			paramValue = JSObjectGetProperty(context, argument, paramName, NULL);
			if (JSValueIsBoolean(context, paramValue))
			{
				bFinalAttempt = JSValueToBoolean(context, paramValue);
			}
			JSStringRelease(paramName);

			paramName = JSStringCreateWithUTF8CString("authToken");
			paramValue = JSObjectGetProperty(context, argument, paramName, NULL);
			if (JSValueIsString(context, paramValue))
			{
				strAuthTokenStr = aamp_JSValueToCString(context, paramValue, NULL);
				strAuthToken = strAuthTokenStr.c_str();
			}
			JSStringRelease(paramName);
		}

		std::string url = aamp_JSValueToCString(context, arguments[0], exception);
		aamp_ApplyPageHttpHeaders(pAAMP->_aamp);
		if (strAuthToken != NULL){
			LOG_WARN(pAAMP,"authToken provided by the App");
			pAAMP->_aamp->SetSessionToken(strAuthToken);
		}
		{
			LOG_WARN(pAAMP," _aamp->Tune(%d, %s, %d, %d, %s)", true, contentType, bFirstAttempt, bFinalAttempt, strTraceId);
			pAAMP->_aamp->Tune(url.c_str(), true, contentType, bFirstAttempt, bFinalAttempt, strTraceId);
		}
	}
	else
	{
       		LOG_ERROR_EX("InvalidArgument: argumentCount=%zu, expected: 1 or 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.load' - 1 or 2 argument required");
	}
	return JSValueMakeUndefined(context);
}


/**
 * @brief Callback invoked from JS to stop active playback
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_stop(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
       		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.stop on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
   	LOG_WARN(pAAMP," aamp->stop()");
	pAAMP->_aamp->Stop();
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set playback rate
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setRate(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setRate on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount < 1)
	{
       		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setRate' - 2 arguments required");
	}
	else
	{
		int overshoot = 0;
		float rate = (float)JSValueToNumber(context, arguments[0], exception);
		// present JS doesn't support overshoot , check for argument count and store.
		if(argumentCount > 1)
		{
			overshoot = (int)JSValueToNumber(context, arguments[1], exception);
		}

                LOG_WARN(pAAMP,"rate=%f, overshoot=%d", rate, overshoot);
		{
			LOG_WARN(pAAMP," _aamp->SetRate(%f, %d)", rate, overshoot);
			pAAMP->_aamp->SetRate(rate, overshoot);
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to perform seek to a particular playback position
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_seek(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

        LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
       		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.seek on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1",argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.seek' - 1 argument required");
	}
	else
	{
		double position = JSValueToNumber(context, arguments[0], exception);
		{
                        
            		LOG_WARN(pAAMP,"_aamp->Seek(%g)",position);
			pAAMP->_aamp->Seek(position);
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to perform seek to live point
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_seekToLive(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.seekToLive on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	{
        	LOG_WARN(pAAMP," _aamp->SeekToLive()");
		pAAMP->_aamp->SeekToLive();
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set video rectangle co-ordinates
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setRect(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setRect on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 4)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 4", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setRect' - 4 arguments required");
	}
	else
	{
		int x = JSValueToNumber(context, arguments[0], exception);
		int y = JSValueToNumber(context, arguments[1], exception);
		int w = JSValueToNumber(context, arguments[2], exception);
		int h = JSValueToNumber(context, arguments[3], exception);
		{
            		LOG_WARN(pAAMP,"  _aamp->SetVideoRectangle(%d, %d, %d, %d)", x,y,w,h);
			pAAMP->_aamp->SetVideoRectangle(x, y, w, h);
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set video mute status
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setVideoMute(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setVideoMute on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{

        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setVideoMute' - 1 argument required");
	}
	else
	{
		bool muted = JSValueToBoolean(context, arguments[0]);
        	LOG_WARN(pAAMP," _aamp->SetVideoMute(%d)", muted);
		pAAMP->_aamp->SetVideoMute(muted);
		// pAAMP->_aamp->SetSubtitleMute(muted);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set audio volume
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setAudioVolume(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setAudioVolume on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAudioVolume' - 1 argument required");
	}
	else
	{
		unsigned int volume = JSValueToNumber(context, arguments[0], exception);
        	LOG_WARN(pAAMP," aamp->SetAudioVolume(%d)", volume);
		pAAMP->_aamp->SetAudioVolume(volume);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set preferred zoom setting
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setZoom(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{

        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setZoom on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setZoom' - 1 argument required");
	}
	else
	{
		std::string zoomStr = aamp_JSValueToCString(context, arguments[0], exception);
		VideoZoomMode zoom = MapZoomMode( zoomStr );
		pAAMP->_aamp->SetVideoZoom(zoom);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set preferred audio language
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLanguage(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLanguage on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLanguage' - 1 argument required");
	}
	else
	{
		std::string lang = aamp_JSValueToCString(context, arguments[0], exception);
		{
			LOG_WARN(pAAMP," _aamp->SetLKanguage(%s)", lang.c_str());
			pAAMP->_aamp->SetLanguage(lang.c_str());
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set list of subscribed tags
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setSubscribeTags(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.subscribedTags on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setSubscribeTags' - 1 argument required");
	}
	else if (!aamp_JSValueIsArray(context, arguments[0]))
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: aamp_JSValueIsArray=%d", aamp_JSValueIsArray(context, arguments[0]));
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setSubscribeTags' - parameter 1 is not an array");
	}
	else
	{
		if(pAAMP->_subscribedTags)
		{
			JSValueUnprotect(pAAMP->_ctx, pAAMP->_subscribedTags);
		}
		pAAMP->_subscribedTags = JSValueToObject(context, arguments[0], NULL);
		if(pAAMP->_subscribedTags)
		{
			JSValueProtect(pAAMP->_ctx, pAAMP->_subscribedTags);
			std::vector<std::string> subscribedTags = aamp_StringArrayToCStringArray(context, arguments[0]);
            		LOG_WARN(pAAMP," _aamp->SetSubscribedTags");
			pAAMP->_aamp->SetSubscribedTags(subscribedTags);
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to add a custom HTTP header/s
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_addCustomHTTPHeader(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{

        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.addCustomHTTPHeader on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 2)
	{

        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.addCustomHTTPHeader' - 2 argument required");
	}
	else
	{
		std::string headerName = aamp_JSValueToCString(context, arguments[0], exception);
		std::vector<std::string> headerVal;

		if (aamp_JSValueIsArray(context, arguments[1]))
		{
			headerVal = aamp_StringArrayToCStringArray(context, arguments[1]);
		}
		else if (JSValueIsString(context, arguments[1]))
		{
			headerVal.reserve(1);
			std::string value =  aamp_JSValueToCString(context, arguments[1], exception);
			headerVal.push_back(value);
		}

		// Don't support empty values now
		if (headerVal.size() == 0)
		{
			LOG_ERROR(pAAMP,"InvalidArgument: Custom header's value is empty");
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.addCustomHTTPHeader' - 2nd argument should be a string or array of strings");
			return JSValueMakeUndefined(context);
		}
		LOG_WARN(pAAMP, "_aamp->AddCustomHTTPHeader headerName= %s headerValSz= %zu", headerName.c_str(), headerVal.size());
		pAAMP->_aamp->AddCustomHTTPHeader(headerName, headerVal);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to remove custom HTTP headers
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_removeCustomHTTPHeader(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
                
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.removeCustomHTTPHeader on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.removeCustomHTTPHeader' - 1 argument required");
	}
	else
	{
		std::string headerName = aamp_JSValueToCString(context, arguments[0], exception);
		LOG_WARN(pAAMP,"  AAMP_removeCustomHTTPHeader headerName= %s",headerName.c_str());
		pAAMP->_aamp->AddCustomHTTPHeader(headerName, std::vector<std::string>());

	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set an ad
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setAds(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        
    	LOG_TRACE("Enter");
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get list of audio tracks
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getAvailableAudioTracks(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
 
   	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getAvailableAudioTracks on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	bool allTrack = false;
	if (argumentCount == 1)
	{
		allTrack = JSValueToBoolean(context, arguments[0]);
	}
	std::string tracks = pAAMP->_aamp->GetAvailableAudioTracks(allTrack);
	if (!tracks.empty())
	{
       		LOG_WARN(pAAMP,"Exit _aamp->GetAvailableAudioTracks(%d) tracks [%s]",allTrack,tracks.c_str());
		return aamp_CStringToJSValue(context, tracks.c_str());
	}
	else
	{
       		LOG_WARN(pAAMP," _aamp->GetAvailableAudioTracks(%d) tracks=NULL", allTrack);
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to get current audio track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getAudioTrack(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

   	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getAudioTrack on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return JSValueMakeNumber(context, pAAMP->_aamp->GetAudioTrack());
}

/**
 * @brief Callback invoked from JS to get current audio track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getAudioTrackInfo(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

   	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getAudioTrackInfo on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
    	LOG_INFO(pAAMP," _aamp->GetAudioTrackInfo()");
	std::string track = pAAMP->_aamp->GetAudioTrackInfo();
	if (!track.empty())
	{
		LOG_INFO(pAAMP," _aamp->GetAudioTrackInfo() [%s]",track.c_str()); 
		return aamp_CStringToJSValue(context, track.c_str());
	}
	else
	{
        	LOG_WARN(pAAMP,"  _aamp->GetAudioTrackInfo() track=NULL");
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to get current text track info
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getTextTrackInfo(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getTextTrackInfo on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string track = pAAMP->_aamp->GetTextTrackInfo();
	if (!track.empty())
	{
		LOG_INFO(pAAMP,"_aamp->GetTextTrackInfo [%s]",track.c_str());
		return aamp_CStringToJSValue(context, track.c_str());
	}
	else
	{   	LOG_WARN(pAAMP,"_aamp->GetTextTrackInfo track=NULL");    
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to get current audio track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getPreferredAudioProperties(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getPreferredAudioProperties on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string audioPreference = pAAMP->_aamp->GetPreferredAudioProperties();
	if (!audioPreference.empty())
	{    
        	LOG_INFO(pAAMP," _aamp->GetPreferredAudioProperties() [%s]",audioPreference.c_str());
		return aamp_CStringToJSValue(context, audioPreference.c_str());
	}
	else
	{
        	LOG_WARN(pAAMP,"_aamp->GetPreferredAudioProperties() audioPreference=NULL");
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to set audio track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setAudioTrack(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setAudioTrack on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAudioTrack' - 1 argument required");
	}
	else
	{
		int index = (int) JSValueToNumber(context, arguments[0], NULL);
		if (index >= 0)
		{
			{
                		LOG_WARN(pAAMP," _aamp->SetAudioTrack(%d)", index);
				pAAMP->_aamp->SetAudioTrack(index);
			}
		}
		else
		{
            		LOG_ERROR(pAAMP,"InvalidArgument: Track index should be >= 0!");
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAudioTrack' - argument should be >= 0");
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get preferred text properties
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getPreferredTextProperties(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{

    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{

        	LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getPreferredTextProperties on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string textPreference = pAAMP->_aamp->GetPreferredTextProperties();
	if (!textPreference.empty())
	{
		LOG_INFO(pAAMP," _aamp->GetPreferredTextProperties() [%s]",textPreference.c_str());
		return aamp_CStringToJSValue(context, textPreference.c_str());
	}
	else
	{
		LOG_WARN(pAAMP," _aamp->GetPreferredTextProperties() textPreference=NULL"); 
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to get list of text tracks
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getAvailableTextTracks(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	
    	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getAvailableTextTracks on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	bool allTrack = false;
	if (argumentCount == 1)
	{
		allTrack = JSValueToBoolean(context, arguments[0]);
	}
	std::string tracks = pAAMP->_aamp->GetAvailableTextTracks(allTrack);
	if (!tracks.empty())
	{
		LOG_WARN(pAAMP,"_aamp->GetAvailableTextTracks(%d) [%s]",allTrack,tracks.c_str());
		return aamp_CStringToJSValue(context, tracks.c_str());
	}
	else
	{
        	LOG_WARN(pAAMP,"_aamp->GetAvailableTextTracks(%d) tracks=NULL",allTrack);
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to get current text track index
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getTextTrack(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getTextTrack on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
        LOG_INFO(pAAMP," _aamp->GetTextTrack()");
	return JSValueMakeNumber(context, pAAMP->_aamp->GetTextTrack());
}

/**
 * @brief Callback invoked from JS to set text track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setTextTrack(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setTextTrack on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1 or 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setTextTrack' - at least 1 argument required");
	}
	else
	{
		int index = (int) JSValueToNumber(context, arguments[0], NULL);
		if (index >= MUTE_SUBTITLES_TRACKID) // -1 disable subtitles, >= 0 subtitle track index
		{
                        LOG_WARN(pAAMP," _aamp->SetTextTrack(%d)", index);
			pAAMP->_aamp->SetTextTrack(index);
		}
		else
		{
                       	LOG_ERROR(pAAMP,"InvalidArgument - track index should be >= 0!");
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Text track index should be >= -1 !");
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get list of video tracks
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getAvailableVideoTracks(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getAvailableAudioTracks on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string tracks = pAAMP->_aamp->GetAvailableVideoTracks();
	if (!tracks.empty())
	{
		LOG_INFO(pAAMP," _aamp->GetAvailableVideoTracks()[%s]",tracks.c_str());
		return aamp_CStringToJSValue(context, tracks.c_str());
	}
	else
	{
		LOG_INFO(pAAMP," _aamp->GetAvailableVideoTracks() tracks=NULL");
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to set video track
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setVideoTracks(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setVideoTrack on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	std::vector<long> bitrateList;
	for (int i = 0; i < argumentCount; i++)
	{
		long bitrate  = JSValueToNumber(context, arguments[i], exception) ;
		LOG_WARN(pAAMP,"_aamp->SetVideoTracks argCount:%d value:%ld",i, bitrate);
		bitrateList.push_back(bitrate);
	}
	pAAMP->_aamp->SetVideoTracks(bitrateList);

	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set license server URL
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLicenseServerURL(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLicenseServerURL on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
               	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1",argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLicenseServerURL' - 1 argument required");
	}
	else
	{
		std::string url = aamp_JSValueToCString(context, arguments[0], exception);
		LOG_WARN(pAAMP," _aamp->SetLicenseServerURL(%s)", url.c_str());
		pAAMP->_aamp->SetLicenseServerURL(url.c_str());
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set the preferred DRM
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setPreferredDRM(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setPreferredDRM on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
	        LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1",argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setPreferredDRM' - 1 argument required");
	}
	else
	{
		std::string drm = aamp_JSValueToCString(context, arguments[0], exception);
		if (strncasecmp(drm.c_str(), "widevine", 8) == 0)
		{
			LOG_WARN(pAAMP,"_aamp->SetPreferredDRM  WideWine");
			pAAMP->_aamp->SetPreferredDRM(eDRM_WideVine);
		}
		if (strncasecmp(drm.c_str(), "playready", 9) == 0)
		{
			LOG_WARN(pAAMP,"_aamp->SetPreferredDRM  PlayReady");
			pAAMP->_aamp->SetPreferredDRM(eDRM_PlayReady);
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to en/disable anonymous request
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setAnonymousRequest(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setAnonymousRequest on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAnonymousRequest' - 1 argument required");
	}
	else
	{
		bool isAnonymousReq = JSValueToBoolean(context, arguments[0]);
        	LOG_WARN(pAAMP," _aamp->SetAnonymousRequest(%d)", isAnonymousReq);
		pAAMP->_aamp->SetAnonymousRequest(isAnonymousReq);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set vod trickplay FPS
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setVODTrickplayFPS(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        LOG_TRACE("Enter");
        AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
        if (!pAAMP)
        {
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
                *exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setAnonymousRequest on instances of AAMP");
                return JSValueMakeUndefined(context);
        }

        if (argumentCount != 1)
        {
               	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
                *exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAnonymousRequest' - 1 argument required");
        }
        else
        {
                int vodTrickplayFPS = (int)JSValueToNumber(context, arguments[0], exception);
                LOG_WARN(pAAMP," _aamp->SetVODTrickplayFPS(%d)", vodTrickplayFPS);
                pAAMP->_aamp->SetVODTrickplayFPS(vodTrickplayFPS);
        }
        return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set alternate playback content URLs
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setAlternateContent(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.SetAlternateContents() on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 2)
	{
                LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.SetAlternateContent' - 1 argument required");
	}
	else
	{
		/*
		 * Parameter format
		 "reservationObject": object {
		 	"reservationId": "773701056",
			"reservationBehavior": number
			"placementRequest": {
			 "id": string,
		         "pts": number,
		         "url": "",
		     },
		 },
		 "promiseCallback": function
	 	 */
		const char *reservationId = NULL;
		const char *adId = NULL;
		const char *adURL = NULL;
		std::string reservationIdBuf, adIdBuf, adURLBuf;
		if (JSValueIsObject(context, arguments[0]))
		{
			//Parse the ad object
			JSObjectRef reservationObject = JSValueToObject(context, arguments[0], NULL);
			if (reservationObject == NULL)
			{
                               	LOG_ERROR(pAAMP,"Unable to convert argument to JSObject");
				return JSValueMakeUndefined(context);
			}
			JSStringRef propName = JSStringCreateWithUTF8CString("reservationId");
			JSValueRef propValue = JSObjectGetProperty(context, reservationObject, propName, NULL);
			if (JSValueIsString(context, propValue))
			{
				reservationIdBuf = aamp_JSValueToCString(context, propValue, NULL);
				reservationId = reservationIdBuf.c_str();
			}
			JSStringRelease(propName);
			
			propName = JSStringCreateWithUTF8CString("placementRequest");
			propValue = JSObjectGetProperty(context, reservationObject, propName, NULL);
			if (JSValueIsObject(context, propValue))
			{
				JSObjectRef adObject = JSValueToObject(context, propValue, NULL);

				JSStringRef adPropName = JSStringCreateWithUTF8CString("id");
				JSValueRef adPropValue = JSObjectGetProperty(context, adObject, adPropName, NULL);
				if (JSValueIsString(context, adPropValue))
				{
					adIdBuf = aamp_JSValueToCString(context, adPropValue, NULL);
					adId = adIdBuf.c_str();
				}
				JSStringRelease(adPropName);

				adPropName = JSStringCreateWithUTF8CString("url");
				adPropValue = JSObjectGetProperty(context, adObject, adPropName, NULL);
				if (JSValueIsString(context, adPropValue))
				{
					adURLBuf = aamp_JSValueToCString(context, adPropValue, NULL);
					adURL = adURLBuf.c_str();
				}
				JSStringRelease(adPropName);
			}
			JSStringRelease(propName);
		}

		JSObjectRef callbackObj = JSValueToObject(context, arguments[1], NULL);

		if (callbackObj != NULL && JSObjectIsFunction(context, callbackObj) && reservationId && adId && adURL)
		{
			if (pAAMP->_promiseCallback)
			{
				JSValueUnprotect(context, pAAMP->_promiseCallback);
			}
			pAAMP->_promiseCallback = callbackObj;
			JSValueProtect(context, pAAMP->_promiseCallback);
			std::string adBreakId(reservationId);  //CID:89434 - Resolve Forward null
			std::string adIdStr(adId);  //CID:89725 - Resolve Forward null
			std::string url(adURL);  //CID:86272 - Resolve Forward null
			LOG_WARN(pAAMP,"pAAMP->_aamp->SetAlternateContents with promiseCallback:%p", callbackObj);
			pAAMP->_aamp->SetAlternateContents(adBreakId, adIdStr, url);
		}
		else
		{
			LOG_ERROR(pAAMP,"Unable to parse the promiseCallback argument");

		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Notify AAMP that the reservation is complete
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_notifyReservationCompletion(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.notifyReservationCompletion() on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 2)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 2", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.notifyReservationCompletion' - 1 argument required");
	}
	else
	{
		std::string reservationId = aamp_JSValueToCString(context, arguments[0], exception);
		long time = (long) JSValueToNumber(context, arguments[1], exception);
		//Need an API in AAMP to notify that placements for this reservation are over and AAMP might have to trim
		//the ads to the period duration or not depending on time param
		LOG_WARN(pAAMP,"Called reservation close for periodId:%s and time:%ld", reservationId.c_str(), time);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Register a VOD ad-break insertion point.
 *
 * JS usage: player.registerVodAdBreak({ breakId, insertionPointSec, breakDurationSec, breakType })
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_registerVodAdBreak(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.registerVodAdBreak() on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1 || !JSValueIsObject(context, arguments[0]))
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1 object", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.registerVodAdBreak' - 1 object argument required");
		return JSValueMakeUndefined(context);
	}

	JSObjectRef breakObj = JSValueToObject(context, arguments[0], NULL);
	if (!breakObj)
	{
		LOG_ERROR(pAAMP,"Unable to convert argument to JSObject");
		return JSValueMakeUndefined(context);
	}

	const char *breakId = NULL;
	double insertionPointSec = 0.0;
	double breakDurationSec = 0.0;
	const char *breakType = NULL;
	std::string breakIdBuf, breakTypeBuf;

	JSStringRef propName;
	JSValueRef propValue;

	propName = JSStringCreateWithUTF8CString("breakId");
	propValue = JSObjectGetProperty(context, breakObj, propName, NULL);
	if (JSValueIsString(context, propValue))
	{
		breakIdBuf = aamp_JSValueToCString(context, propValue, NULL);
		breakId = breakIdBuf.c_str();
	}
	JSStringRelease(propName);

	propName = JSStringCreateWithUTF8CString("insertionPointSec");
	propValue = JSObjectGetProperty(context, breakObj, propName, NULL);
	if (JSValueIsNumber(context, propValue))
		insertionPointSec = JSValueToNumber(context, propValue, NULL);
	JSStringRelease(propName);

	propName = JSStringCreateWithUTF8CString("breakDurationSec");
	propValue = JSObjectGetProperty(context, breakObj, propName, NULL);
	if (JSValueIsNumber(context, propValue))
		breakDurationSec = JSValueToNumber(context, propValue, NULL);
	JSStringRelease(propName);

	propName = JSStringCreateWithUTF8CString("breakType");
	propValue = JSObjectGetProperty(context, breakObj, propName, NULL);
	if (JSValueIsString(context, propValue))
	{
		breakTypeBuf = aamp_JSValueToCString(context, propValue, NULL);
		breakType = breakTypeBuf.c_str();
	}
	JSStringRelease(propName);

	if (breakId && breakType)
	{
		LOG_WARN(pAAMP,"registerVodAdBreak breakId=%s type=%s insertionPt=%.3f dur=%.3f",
			breakId, breakType, insertionPointSec, breakDurationSec);
		pAAMP->_aamp->RegisterVodAdBreak(std::string(breakId), insertionPointSec,
		                                  breakDurationSec, std::string(breakType));
	}
	else
	{
		LOG_ERROR(pAAMP,"registerVodAdBreak: missing required breakId or breakType");
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Cancel a registered VOD ad-break that has not yet started.
 *
 * JS usage: player.cancelVodAdBreak(breakId)
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_cancelVodAdBreak(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.cancelVodAdBreak() on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.cancelVodAdBreak' - 1 argument required");
		return JSValueMakeUndefined(context);
	}

	std::string breakId = aamp_JSValueToCString(context, arguments[0], exception);
	LOG_WARN(pAAMP,"cancelVodAdBreak breakId=%s", breakId.c_str());
	pAAMP->_aamp->CancelVodAdBreak(breakId);
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set linear trickplay FPS
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLinearTrickplayFPS(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
        LOG_TRACE("Enter");
        AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
        if (!pAAMP)
        {
                LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
                *exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setAnonymousRequest on instances of AAMP");
                return JSValueMakeUndefined(context);
        }

        if (argumentCount != 1)
        {
               	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
                *exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setAnonymousRequest' - 1 argument required");
        }
        else
        {
                int linearTrickplayFPS = (int)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP," _aamp->SetLinearTrickplayFPS(%d)", linearTrickplayFPS);
                pAAMP->_aamp->SetLinearTrickplayFPS(linearTrickplayFPS);
        }
        return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set live offset
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLiveOffset(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLiveOffset on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
       	 	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLiveOffset' - 1 argument required");
	}
	else
	{
		double liveOffset = (double)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP," _aamp->SetLiveOffset(%lf)", liveOffset);
		pAAMP->_aamp->SetLiveOffset(liveOffset);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set live offset for 4K
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLiveOffset4K(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLiveOffset4K on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLiveOffset4K' - 1 argument required");
	}
	else
	{
		double liveOffset = (double)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP," _aamp->SetLiveOffset4K(%lf)",liveOffset);
		pAAMP->_aamp->SetLiveOffset4K(liveOffset);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set download stall timeout value
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setDownloadStallTimeout(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setDownloadStallTimeout on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setDownloadStallTimeout' - 1 argument required");
	}
	else
	{
		int stallTimeout = (int)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP,"_aamp->SetDownloadStallTimeout(%d)",stallTimeout);
		pAAMP->_aamp->SetDownloadStallTimeout(stallTimeout);
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set download start timeout value
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setDownloadStartTimeout(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setDownloadStartTimeout on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setDownloadStartTimeout' - 1 argument required");
	}
	else
	{
		int startTimeout = (int)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP,"SetDownloadStartTimeout %d",startTimeout);
		pAAMP->_aamp->SetDownloadStartTimeout(startTimeout);
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set network timeout value
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setNetworkTimeout(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setNetworkTimeout on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		
       		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setNetworkTimeout' - 1 argument required");
	}
	else
	{
		double networkTimeout = (double)JSValueToNumber(context, arguments[0], exception);
        	LOG_WARN(pAAMP," _aamp->SetNetworkTimeout %lf",networkTimeout);
		pAAMP->_aamp->SetNetworkTimeout(networkTimeout);
	}

	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to enable/disable CC rendering
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setClosedCaptionStatus(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setClosedCaptionStatus on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setClosedCaptionStatus' - 1 argument required");
	}
	else
	{
		bool enabled = JSValueToBoolean(context, arguments[0]);
        	LOG_WARN(pAAMP,"_aamp->SetCCStatus(%d)", enabled);
		pAAMP->_aamp->SetCCStatus(enabled);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set text style
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setTextStyleOptions(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setTextStyleOptions on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setTextStyleOptions' - 1 argument required");
	}
	else
	{
		if (JSValueIsString(context, arguments[0]))
		{
			std::string options = aamp_JSValueToCString(context, arguments[0], NULL);
			LOG_WARN(pAAMP,"_aamp->SetTextStyle(%s)", options.c_str());
			pAAMP->_aamp->SetTextStyle(options);
		}
		else
		{
			LOG_ERROR(pAAMP,"InvalidArgument: Argument should be JSON formatted string");
			*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setTextStyleOptions' - argument should be JSON formatted string");
		}
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get text style
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getTextStyleOptions(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getTextStyleOptions on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	std::string options = pAAMP->_aamp->GetTextStyle();
	if (!options.empty())
	{
		LOG_INFO(pAAMP,"_aamp->GetTextStyle() [%s]",options.c_str());
		return aamp_CStringToJSValue(context, options.c_str());
	}
	else
	{
		LOG_WARN(pAAMP,"_aamp->GetTextStyle() options=NULL");
		return JSValueMakeUndefined(context);
	}
}

/**
 * @brief Callback invoked from JS to set the preferred language format
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLanguageFormat(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLanguageFormat on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 2)
	{
       		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLanguageFormat' - 2 argument required");
	}
	else
	{
		int preferredFormat = (int) JSValueToNumber(context, arguments[0], NULL);
		bool useRole = JSValueToBoolean(context, arguments[1]);
		LOG_WARN(pAAMP," aamp->SetLanguageFormat(%d, %d)", preferredFormat, useRole);
		pAAMP->_aamp->SetLanguageFormat((LangCodePreference) preferredFormat, useRole);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to set the license caching config
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setLicenseCaching(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setLicenseCaching on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		
        	LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setLicenseCaching' - 1 argument required");
	}
	else
	{
		bool enabled = JSValueToBoolean(context, arguments[0]);
		LOG_WARN(pAAMP," _aamp->SetLicenseCaching %d)",enabled);
		pAAMP->_aamp->SetLicenseCaching(enabled);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to get playback stats
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_getPlaybackStats(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP || !pAAMP->_aamp)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.getPlayBackStats on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	return aamp_CStringToJSValue(context, pAAMP->_aamp->GetPlaybackStats().c_str());
}

/**
 * @brief Callback invoked from JS to set content protection data update timeout value on key rotation
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setContentProtectionDataUpdateTimeout(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if (!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setContentProtectionDataUpdateTimeout on instances of AAMP");
		return JSValueMakeUndefined(context);
	}

	if (argumentCount != 1)
	{
		LOG_ERROR(pAAMP,"InvalidArgument: argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setContentProtectionDataUpdateTimeout' - 1 argument required");
	}
	else
	{
		int contentProtectionDataUpdateTimeout = (int)JSValueToNumber(context, arguments[0], exception);
		LOG_WARN(pAAMP," _aamp->SetContentProtectionDataUpdateTimeout %d",contentProtectionDataUpdateTimeout);
		pAAMP->_aamp->SetContentProtectionDataUpdateTimeout(contentProtectionDataUpdateTimeout);
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to update content protection data value on key rotation
 *
 * @param[in] ctx JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setContentProtectionDataConfig(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
	LOG_TRACE("Enter");
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
	if(!pAAMP)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		*exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setContentProtectionDataConfig on instances of AAMP");
		return JSValueMakeUndefined(context);
	}
	if (argumentCount == 1 && JSValueIsObject(context, arguments[0]))
	{
		std::string jsonbuffer = aamp_JSValueToJSONCString(context,arguments[0], exception);
		LOG_WARN(pAAMP," Response json call ProcessContentProtection %s",jsonbuffer.c_str());
		pAAMP->_aamp->ProcessContentProtectionDataConfig(jsonbuffer.c_str());
	}
	else
	{
        	LOG_ERROR(pAAMP,"IvalidArgument - argumentCount=%zu, expected: 1", argumentCount);
		*exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute setContentProtectionDataConfig() - 1 argument of type IConfig required");
	}
	return JSValueMakeUndefined(context);
}

/**
 * @brief Callback invoked from JS to Enable/Disable Dynamic DRM Config support
 *
 * @param[in] context JS execution context
 * @param[in] function JSObject that is the function being called
 * @param[in] thisObject JSObject that is the 'this' variable in the function's scope
 * @param[in] argumentCount number of args
 * @param[in] arguments[] JSValue array of args
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 *
 * @retval JSValue that is the function's return value
 */
static JSValueRef AAMP_setRuntimeDRMConfig(JSContextRef context, JSObjectRef function, JSObjectRef thisObject, size_t argumentCount, const JSValueRef arguments[], JSValueRef *exception)
{
       LOG_TRACE("Enter");
       AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject);
       if (!pAAMP)
       {
               LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
               *exception = aamp_GetException(context, AAMPJS_MISSING_OBJECT, "Can only call AAMP.setDynamicDRMConfig on instances of AAMP");
               return JSValueMakeUndefined(context);
       }
       if(argumentCount != 1)
       {
               LOG_ERROR(pAAMP,"IvalidArgument - argumentCount=%zu, expected: 1", argumentCount);
               *exception = aamp_GetException(context, AAMPJS_INVALID_ARGUMENT, "Failed to execute 'AAMP.setDynamicDRMConfig - 1 argument required");
       }
       else
       {
               bool DynamicDRMSupport = (bool)JSValueToBoolean(context, arguments[0]);
               LOG_WARN(pAAMP," _aamp->SetRuntimeDRMConfigSupport %d",DynamicDRMSupport);
               pAAMP->_aamp->SetRuntimeDRMConfigSupport(DynamicDRMSupport);
       }
       return JSValueMakeUndefined(context);
}

/**
 * @brief Array containing the AAMP's statically declared functions
 */
static const JSStaticFunction AAMP_staticfunctions[] =
{
	{ "addEventListener", AAMP_addEventListener, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "removeEventListener", AAMP_removeEventListener, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setProperties", AAMP_setProperties, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getProperties", AAMP_getProperties, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "tune", AAMP_tune, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "load", AAMP_load, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "stop", AAMP_stop, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setRate", AAMP_setRate, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "seek", AAMP_seek, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "seekToLive", AAMP_seekToLive, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setRect", AAMP_setRect, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setZoom", AAMP_setZoom, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLanguage", AAMP_setLanguage, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setSubscribeTags", AAMP_setSubscribeTags, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setAds", AAMP_setAds, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "subscribeTimedMetadata", AAMP_setSubscribeTags, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getAvailableVideoTracks", AAMP_getAvailableVideoTracks, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setVideoTracks", AAMP_setVideoTracks, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getAvailableAudioTracks", AAMP_getAvailableAudioTracks, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getAudioTrack", AAMP_getAudioTrack, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getAudioTrackInfo", AAMP_getAudioTrackInfo, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getTextTrackInfo", AAMP_getTextTrackInfo, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getPreferredAudioProperties", AAMP_getPreferredAudioProperties, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getPreferredTextProperties", AAMP_getPreferredTextProperties, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setAudioTrack", AAMP_setAudioTrack, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getAvailableTextTracks", AAMP_getAvailableTextTracks, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getTextTrack", AAMP_getTextTrack, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setTextTrack", AAMP_setTextTrack, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setVideoMute", AAMP_setVideoMute, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setAudioVolume", AAMP_setAudioVolume, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "addCustomHTTPHeader", AAMP_addCustomHTTPHeader, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "removeCustomHTTPHeader", AAMP_removeCustomHTTPHeader, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLicenseServerURL", AAMP_setLicenseServerURL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setPreferredDRM", AAMP_setPreferredDRM, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setAnonymousRequest", AAMP_setAnonymousRequest, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setVODTrickplayFPS", AAMP_setVODTrickplayFPS, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLinearTrickplayFPS", AAMP_setLinearTrickplayFPS, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLiveOffset", AAMP_setLiveOffset, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLiveOffset4K", AAMP_setLiveOffset4K, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setDownloadStallTimeout", AAMP_setDownloadStallTimeout, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setDownloadStartTimeout", AAMP_setDownloadStartTimeout, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setNetworkTimeout", AAMP_setNetworkTimeout, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setAlternateContent", AAMP_setAlternateContent, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "notifyReservationCompletion", AAMP_notifyReservationCompletion, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "registerVodAdBreak", AAMP_registerVodAdBreak, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "cancelVodAdBreak", AAMP_cancelVodAdBreak, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setClosedCaptionStatus", AAMP_setClosedCaptionStatus, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setTextStyleOptions", AAMP_setTextStyleOptions, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getTextStyleOptions", AAMP_getTextStyleOptions, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLanguageFormat", AAMP_setLanguageFormat, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setLicenseCaching", AAMP_setLicenseCaching, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "getPlaybackStatistics", AAMP_getPlaybackStats, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setContentProtectionDataConfig", AAMP_setContentProtectionDataConfig, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "setContentProtectionDataUpdateTimeout", AAMP_setContentProtectionDataUpdateTimeout, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "configRuntimeDRM", AAMP_setRuntimeDRMConfig, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ NULL, NULL, 0 }
};


/**
 * @brief Callback invoked when an object of AAMP is finalized
 * @param[in] thisObject JSObject being finalized
 */
static void AAMP_finalize(JSObjectRef thisObject)
{
        
	AAMP_JS* pAAMP = (AAMP_JS*)JSObjectGetPrivate(thisObject); 
	LOG_WARN_EX("object=%p", thisObject);
	if (pAAMP == NULL)
	{
		LOG_ERROR_EX("JSObjectGetPrivate returned NULL!");
		return;
	}
	JSObjectSetPrivate(thisObject, NULL);

	while (pAAMP->_listeners != NULL)
	{
		AAMPEventType eventType = pAAMP->_listeners->_type;
		JSObjectRef   jsCallback  = pAAMP->_listeners->_jsCallback;

		AAMP_JSListener::RemoveEventListener(pAAMP, eventType, jsCallback);
	}

	if (pAAMP->_ctx != NULL) {
		JSValueUnprotect(pAAMP->_ctx, pAAMP->_eventType);
		if(pAAMP->_subscribedTags) {
			JSValueUnprotect(pAAMP->_ctx, pAAMP->_subscribedTags);
		}
		if(pAAMP->_promiseCallback) {
			JSValueUnprotect(pAAMP->_ctx, pAAMP->_promiseCallback);
		}
	}

	{
		std::lock_guard<std::mutex> guard(jsMutex);
		if (NULL != _allocated_aamp)
		{
			//when finalizing JS object, don't generate state change events
			LOG_WARN(pAAMP," aamp->Stop(false)");
			_allocated_aamp->Stop(false, true);  // sendStateChangeEvent=false, forceCleanup=true
			LOG_WARN(pAAMP,"delete aamp %p",_allocated_aamp);
			SAFE_DELETE(_allocated_aamp);
		}
	}
	SAFE_DELETE(pAAMP);

	//disable CC rendering so that state will not be persisted between two different sessions.
	AAMPLOG_WARN("Disabling CC");
	PlayerCCManager::GetInstance()->SetStatus(false);
}


/**
 * @brief Structure contains properties and callbacks of AAMP object
 */
static const JSClassDefinition AAMP_class_def =
{
	0,
	kJSClassAttributeNone,
	"__AAMP__class",
	NULL,
	AAMP_static_values,
	AAMP_staticfunctions,
	NULL,
	NULL, // _allocated_aamp is reused, so don't clean when one object goes out of scope
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	AAMP_class_constructor,
	NULL,
	NULL
};


/**
 * @brief Creates a JavaScript class of AAMP for use with JSObjectMake
 * @retval singleton instance of JavaScript class created
 */
static JSClassRef AAMP_class_ref() {
	static JSClassRef _classRef = NULL;
	if (!_classRef) {
		_classRef = JSClassCreate(&AAMP_class_def);
	}
	return _classRef;
}


/**
 * @brief Callback invoked from JS to get the AD_PLAYBACK_STARTED property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_AD_PLAYBACK_STARTED(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "adPlaybackStarted");
}


/**
 * @brief Callback invoked from JS to get the AD_PLAYBACK_COMPLETED property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_AD_PLAYBACK_COMPLETED(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "adPlaybackCompleted");
}


/**
 * @brief Callback invoked from JS to get the AD_PLAYBACK_INTERRUPTED property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_AD_PLAYBACK_INTERRUPTED(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "adPlaybackInterrupted");
}


/**
 * @brief Callback invoked from JS to get the BUFFERING_BEGIN property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_BUFFERING_BEGIN(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "bufferingBegin");
}


/**
 * @brief Callback invoked from JS to get the BUFFERING_END property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_BUFFERING_END(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "bufferingEnd");
}


/**
 * @brief Callback invoked from JS to get the DECODER_AVAILABLE property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_DECODER_AVAILABLE(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "decoderAvailable");
}

/**
 * @brief Callback invoked from JS to get the DRM_METADATA_INFO_AVAILABLE property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_DRM_METADATA_INFO_AVAILABLE(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "drmMetadataInfoAvailable");
}

/**
 * @brief Callback invoked from JS to get the ENTERING_LIVE property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_ENTERING_LIVE(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "enteringLive");
}


/**
 * @brief Callback invoked from JS to get the MEDIA_OPENED property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_MEDIA_OPENED(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "mediaOpened");
}


/**
 * @brief Callback invoked from JS to get the MEDIA_STOPPED property value
 * @param[in] context JS execution context
 * @param[in] thisObject JSObject to search for the property
 * @param[in] propertyName JSString containing the name of the property to get
 * @param[out] exception pointer to a JSValueRef in which to return an exception, if any
 * @retval property's value if object has the property, otherwise NULL
 */
static JSValueRef EventType_getproperty_MEDIA_STOPPED(JSContextRef context, JSObjectRef thisObject, JSStringRef propertyName, JSValueRef* exception)
{
	LOG_TRACE("Enter");
	return aamp_CStringToJSValue(context, "mediaStopped");
}


/**
 * @brief Array containing the EventType's statically declared value properties
 */
static const JSStaticValue EventType_staticprops[] =
{
	{ "AD_PLAYBACK_STARTED", EventType_getproperty_AD_PLAYBACK_STARTED, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "AD_PLAYBACK_COMPLETED", EventType_getproperty_AD_PLAYBACK_COMPLETED, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "AD_PLAYBACK_INTERRUPTED", EventType_getproperty_AD_PLAYBACK_INTERRUPTED, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "BUFFERING_BEGIN", EventType_getproperty_BUFFERING_BEGIN, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "BUFFERING_END", EventType_getproperty_BUFFERING_END, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "DECODER_AVAILABLE", EventType_getproperty_DECODER_AVAILABLE, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "DRM_METADATA_INFO_AVAILABLE",
		EventType_getproperty_DRM_METADATA_INFO_AVAILABLE, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "ENTERING_LIVE", EventType_getproperty_ENTERING_LIVE, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "MEDIA_OPENED", EventType_getproperty_MEDIA_OPENED, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ "MEDIA_STOPPED", EventType_getproperty_MEDIA_STOPPED, NULL, kJSPropertyAttributeDontDelete | kJSPropertyAttributeReadOnly },
	{ NULL, NULL, NULL, 0 }
};


/**
 * @brief Callback invoked from JS when an object of EventType is first created
 * @param[in] ctx JS execution context
 * @param[in] thisObject JSObject being created
 */
static void EventType_init(JSContextRef ctx, JSObjectRef thisObject)
{
	LOG_TRACE("Enter");
}


/**
 * @brief Callback invoked when an object of EventType is finalized
 * @param[in] thisObject JSObject being finalized
 */
static void EventType_finalize(JSObjectRef thisObject)
{
	LOG_TRACE("Enter");
}


/**
 * @brief Structure contains properties and callbacks of EventType object
 */
static const JSClassDefinition EventType_object_def =
{
	0,
	kJSClassAttributeNone,
	"__EventType",
	NULL,
	EventType_staticprops,
	NULL,
	EventType_init,
	EventType_finalize,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL,
	NULL
};


/**
 * @brief Creates a JavaScript class of EventType for use with JSObjectMake
 * @retval singleton instance of JavaScript class created
 */
static JSClassRef EventType_class_ref() {
	static JSClassRef _classRef = NULL;
	if (!_classRef) {
		_classRef = JSClassCreate(&EventType_object_def);
	}
	return _classRef;
}


/**
 * @brief Create a EventType JS object
 * @param[in] context JS execute context
 * @retval JSObject of EventType
 */
JSObjectRef AAMP_JS_AddEventTypeClass(JSGlobalContextRef context)
{
        LOG_TRACE("context=%p", context);

	JSObjectRef obj = JSObjectMake(context, EventType_class_ref(), context);

	return obj;
}


/**
 *   @brief  Load aamp JS bindings.
 */
void aamp_LoadJS(void* context, void* playerInstanceAAMP)
{
	LOG_WARN_EX("context=%p, aamp=%p", context, playerInstanceAAMP);
	JSGlobalContextRef jsContext = (JSGlobalContextRef)context;
	
	AAMP_JS* pAAMP = new AAMP_JS();
	pAAMP->_ctx = jsContext;
	if (NULL != playerInstanceAAMP)
	{
		pAAMP->_aamp = (PlayerInstanceAAMP*)playerInstanceAAMP;
	}
	else
	{
		std::lock_guard<std::mutex> guard(jsMutex);
		if (NULL == _allocated_aamp )
		{
			_allocated_aamp = new PlayerInstanceAAMP(NULL, NULL, true);
			LOG_WARN_EX("create aamp %p", _allocated_aamp);
		}
		else
		{
			LOG_WARN_EX("reuse aamp %p", _allocated_aamp);
		}
		pAAMP->_aamp = _allocated_aamp;
	}

	pAAMP->_listeners = NULL;

	//Get PLAYER ID and store for future use in logging
	pAAMP->iPlayerId = pAAMP->_aamp->GetId();
	//Get jsinfo config for INFO logging
	pAAMP->bInfoEnabled =  pAAMP->_aamp->IsJsInfoLoggingEnabled();
	
	// Set tuned event configuration to playlist indexed
	pAAMP->_aamp->SetTuneEventConfig(eTUNED_EVENT_ON_PLAYLIST_INDEXED);
	// Set EnableVideoRectangle to false, this is tied to westeros config
	pAAMP->_aamp->EnableVideoRectangle(false);

	pAAMP->_eventType = AAMP_JS_AddEventTypeClass(jsContext);
	JSValueProtect(jsContext, pAAMP->_eventType);

	pAAMP->_subscribedTags = NULL;
	pAAMP->_promiseCallback = NULL;
	AAMP_JSListener::AddEventListener(pAAMP, AAMP_EVENT_AD_RESOLVED, NULL);

	JSObjectRef classObj = JSObjectMake(jsContext, AAMP_class_ref(), pAAMP);
	JSObjectRef globalObj = JSContextGetGlobalObject(jsContext);
	JSStringRef str = JSStringCreateWithUTF8CString("AAMP");
	JSObjectSetProperty(jsContext, globalObj, str, classObj, kJSPropertyAttributeReadOnly, NULL);
	JSStringRelease(str);
}

/**
 * @brief  Unload aamp JS bindings.
 *
 */
void aamp_UnloadJS(void* context)
{
	LOG_WARN_EX("context=%p", context);
	JSGlobalContextRef jsContext = (JSGlobalContextRef)context;
	JSObjectRef globalObj = JSContextGetGlobalObject(jsContext);
	JSStringRef str = JSStringCreateWithUTF8CString("AAMP");
	if( str )
	{
		JSValueRef aamp = JSObjectGetProperty(jsContext, globalObj, str, NULL);
		if( aamp )
		{
			JSObjectRef aampObj = JSValueToObject(jsContext, aamp, NULL);
			if( aampObj )
			{
				// Only a single AAMP object is available in this JS context which is added at the time of webpage load
				// So it makes sense to remove the object when webpage is unloaded.
				AAMP_finalize(aampObj);
			}
			//use JSObjectDeleteProperty instead of JSObjectSetProperty when trying to invalidate a read-only property
			JSObjectDeleteProperty(jsContext, globalObj, str, NULL);
			
			// Force a garbage collection to clean-up all AAMP objects.
			LOG_TRACE("JSGarbageCollect() context=%p", context);
			JSGarbageCollect(jsContext);
		}
		JSStringRelease(str);
	}
}

#ifdef __GNUC__
/**
 * @brief Stops any prevailing AAMP instances before exit of program
 */
void __attribute__ ((destructor(101))) _aamp_term()
{
	LOG_TRACE("Enter");
	if (NULL != _allocated_aamp)
	{
		LOG_WARN_EX("stopping aamp");
		//when finalizing JS object, don't generate state change events
		_allocated_aamp->Stop(false, true);  // sendStateChangeEvent=false, forceCleanup=true
		LOG_WARN_EX("stopped aamp");
		delete _allocated_aamp;
		_allocated_aamp = NULL;
		//Clear any active js mediaplayer instances on term.
		// Guarded here: when aamp_UnloadJSController() has already been called from
		// main() (the expected path), _allocated_aamp is NULL and we skip this call
		// entirely.  That matters because destructor(101) fires after C++ static
		// object destructors, so AAMPMediaPlayer_JS::_jsMediaPlayerInstances may
		// already be destroyed — accessing it then would be undefined behaviour.
		ClearAAMPPlayerInstances();
	}
}
#endif
