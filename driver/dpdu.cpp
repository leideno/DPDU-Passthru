#include "pch.h"
#include "dpdu.h"
#include "Logger.h"
#include "Settings.h"
#include "DebugWindow.h"
#include "pdu_api.h"
#include "j2534/shim_loader.h"
#include "ComLogicalLink.h"
#include "version.h"

#include <chrono>
#include <vector>
#include <string>
#include <map>
#include <algorithm>
#include <mutex>
#include <cstring>
#include <utility>

namespace
{
	std::mutex g_apiLock;
	std::vector<cPassThruInfo> m_registryList;
	unsigned long m_deviceID = 0;
	bool m_deviceOpen = false;
	UNUM32 m_connectedMod = PDU_HANDLE_UNDEF;
	void* m_pAPITag = nullptr;
	bool m_constructed = false;
	std::chrono::steady_clock::time_point m_constructTime;

	UNUM32 m_nextObjectId = 1;
	UNUM32 m_nextCllHandle = 1;

	struct ObjectInfo
	{
		T_PDU_OBJT Type;
		std::string Shortname;
	};
	std::map<UNUM32, ObjectInfo> m_objectIdMap;
	std::map<std::pair<UNUM32, std::string>, UNUM32> m_objectIdByKey;

	std::map<UNUM32, std::shared_ptr<ComLogicalLink>> m_commChannels;
	std::map<UNUM32, void*> m_cllTags;
	std::map<UNUM32, CALLBACKFNC> m_cllCallbacks;
	CALLBACKFNC m_moduleCallback = nullptr;
	void* m_moduleTag = nullptr;
	CALLBACKFNC m_systemCallback = nullptr;

	std::string ToUtf8(const tstring& value)
	{
#ifdef _UNICODE
		int len = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, nullptr, 0, nullptr, nullptr);
		if (len <= 0)
		{
			return std::string();
		}
		std::string result(static_cast<size_t>(len), '\0');
		WideCharToMultiByte(CP_UTF8, 0, value.c_str(), -1, &result[0], len, nullptr, nullptr);
		result.resize(static_cast<size_t>(len - 1));
		return result;
#else
		return value;
#endif
	}

	std::shared_ptr<ComLogicalLink> FindCLL(UNUM32 hCLL)
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		auto it = m_commChannels.find(hCLL);
		return (it != m_commChannels.end()) ? it->second : nullptr;
	}

	bool IsValidObjectType(UNUM32 type)
	{
		return type == PDU_OBJT_PROTOCOL || type == PDU_OBJT_BUSTYPE ||
			type == PDU_OBJT_IO_CTRL || type == PDU_OBJT_COMPARAM ||
			type == PDU_OBJT_PINTYPE || type == PDU_OBJT_RESOURCE;
	}

	bool LookupObject(UNUM32 objectId, ObjectInfo& info)
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		auto it = m_objectIdMap.find(objectId);
		if (it == m_objectIdMap.end())
		{
			return false;
		}
		info = it->second;
		return true;
	}

	void __stdcall DispatchPduEvent(T_PDU_EVT_DATA eventType, UNUM32 hMod, UNUM32 hCLL, void* pCllTag, void* /*pAPITag*/)
	{
		CALLBACKFNC callback = nullptr;
		void* cllTag = pCllTag;
		void* apiTag = nullptr;

		{
			std::lock_guard<std::mutex> lock(g_apiLock);
			apiTag = m_pAPITag;

			auto it = m_cllCallbacks.find(hCLL);
			if (it != m_cllCallbacks.end() && it->second != nullptr)
			{
				callback = it->second;
			}
			else if (m_moduleCallback != nullptr && hMod != PDU_HANDLE_UNDEF)
			{
				callback = m_moduleCallback;
				if (cllTag == nullptr)
				{
					auto tagIt = m_cllTags.find(hCLL);
					cllTag = (tagIt != m_cllTags.end()) ? tagIt->second : m_moduleTag;
				}
			}
			else
			{
				callback = m_systemCallback;
				if (cllTag == nullptr)
				{
					auto tagIt = m_cllTags.find(hCLL);
					cllTag = (tagIt != m_cllTags.end()) ? tagIt->second : nullptr;
				}
			}
		}

		if (callback != nullptr)
		{
			callback(eventType, hMod, hCLL, cllTag, apiTag);
		}
	}
}

bool GetPduObjectShortname(UNUM32 objectId, std::string& shortname)
{
	ObjectInfo info;
	if (!LookupObject(objectId, info) || info.Type != PDU_OBJT_COMPARAM)
	{
		return false;
	}
	shortname = info.Shortname;
	return true;
}

UNUM32 RegisterPduObject(T_PDU_OBJT objectType, const char* shortname)
{
	if (shortname == nullptr)
	{
		return PDU_ID_UNDEF;
	}

	std::lock_guard<std::mutex> lock(g_apiLock);
	auto key = std::make_pair(static_cast<UNUM32>(objectType), std::string(shortname));
	auto it = m_objectIdByKey.find(key);
	if (it != m_objectIdByKey.end())
	{
		return it->second;
	}

	// Reserve PDU_ID_UNDEF/PDU_HANDLE_UNDEF and keep IDs stable for the session.
	while (m_nextObjectId >= PDU_ID_UNDEF)
	{
		m_nextObjectId = 1;
	}
	UNUM32 id = m_nextObjectId++;
	m_objectIdMap.insert({ id, ObjectInfo{ objectType, key.second } });
	m_objectIdByKey.insert({ key, id });
	return id;
}

void* GetPduApiTag()
{
	return m_pAPITag;
}

UNUM32 GetConnectedModuleHandle()
{
	std::lock_guard<std::mutex> lock(g_apiLock);
	return m_connectedMod;
}

T_PDU_ERROR __stdcall PDUConstruct(CHAR8* OptionStr, void* pAPITag)
{
	LOGGER.logInfo("PDUConstruct", "dpdu-passthru version: %s, OptionStr: %s", BUILD_VERSION, OptionStr ? OptionStr : "");

	std::lock_guard<std::mutex> lock(g_apiLock);
	if (m_constructed)
	{
		return PDU_ERR_SHARING_VIOLATION;
	}

	// Discover available J2534 interfaces; no device/library is opened until PDUModuleConnect.
	m_registryList.clear();
	std::set<cPassThruInfo> reg;
	shim_enumPassThruInterfaces(reg);
	std::copy(reg.begin(), reg.end(), std::back_inserter(m_registryList));

	m_objectIdMap.clear();
	m_objectIdByKey.clear();
	m_commChannels.clear();
	m_cllTags.clear();
	m_cllCallbacks.clear();
	m_moduleCallback = nullptr;
	m_moduleTag = nullptr;
	m_systemCallback = nullptr;
	m_nextObjectId = 1;
	m_nextCllHandle = 1;
	m_deviceID = 0;
	m_deviceOpen = false;
	m_connectedMod = PDU_HANDLE_UNDEF;
	m_pAPITag = pAPITag;
	m_constructTime = std::chrono::steady_clock::now();
	m_constructed = true;

	// Create the trace window on the caller's thread, never from DllMain (loader lock).
	if (Settings::ShowDebugWindow)
	{
		DebugWindow::Create();
	}

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUDestruct()
{
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		if (!m_constructed)
		{
			return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
		}
	}

	// Disconnect all logical links before releasing the module.
	std::vector<std::shared_ptr<ComLogicalLink>> links;
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		for (const auto& entry : m_commChannels)
		{
			links.push_back(entry.second);
		}
		m_commChannels.clear();
	}
	for (const auto& cll : links)
	{
		cll->Disconnect();
	}

	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		if (m_deviceOpen && _PassThruClose != nullptr)
		{
			_PassThruClose(m_deviceID);
		}
		shim_unloadLibrary();

		m_registryList.clear();
		m_objectIdMap.clear();
		m_objectIdByKey.clear();
		m_cllTags.clear();
		m_cllCallbacks.clear();
		m_moduleCallback = nullptr;
		m_moduleTag = nullptr;
		m_systemCallback = nullptr;
		m_deviceID = 0;
		m_deviceOpen = false;
		m_connectedMod = PDU_HANDLE_UNDEF;
		m_pAPITag = nullptr;
		m_constructed = false;
	}

	// Keep the trace window alive briefly after the API session ends, with an
	// abortable countdown (Settings::TraceCloseTimeout; 0 = keep open).
	DebugWindow::ScheduleClose(Settings::TraceCloseTimeout);

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUModuleConnect(UNUM32 hMod)
{
	std::lock_guard<std::mutex> lock(g_apiLock);
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (hMod >= m_registryList.size() || m_registryList[hMod].FunctionLibrary.empty())
	{
		LOGGER.logWarn("PDUModuleConnect", "Invalid hMod %u", hMod);
		return PDU_ERR_INVALID_HANDLE;
	}
	if (m_connectedMod == hMod && m_deviceOpen)
	{
		return PDU_STATUS_NOERROR;
	}
	if (shim_hasLibraryLoaded())
	{
		LOGGER.logWarn("PDUModuleConnect", "Another J2534 library is already loaded");
		return PDU_ERR_MODULE_NOT_CONNECTED;
	}

	LOGGER.logInfo("PDUModuleConnect", "Connecting to module: %u, library: %s", hMod, ToUtf8(m_registryList[hMod].FunctionLibrary).c_str());
	if (!shim_loadLibrary(m_registryList[hMod].FunctionLibrary.c_str()))
	{
		LOGGER.logWarn("PDUModuleConnect", "shim_loadLibrary failed");
		return PDU_ERR_MODULE_NOT_CONNECTED;
	}

	// SAE J2534-2 Section 5: pName must begin with "J2534-2:" to enable J2534-2
	// features (_PS protocols and J1962_PINS pin selection).
	long ptret = _PassThruOpen(const_cast<CHAR8*>("J2534-2:"), &m_deviceID);
	if (ptret != STATUS_NOERROR)
	{
		LOGGER.logWarn("PDUModuleConnect", "_PassThruOpen(\"J2534-2:\") failed: %d, trying J2534-1", ptret);
		ptret = _PassThruOpen(nullptr, &m_deviceID);
	}
	if (ptret != STATUS_NOERROR)
	{
		LOGGER.logWarn("PDUModuleConnect", "_PassThruOpen failed: %d", ptret);
		shim_unloadLibrary();
		m_deviceID = 0;
		return PDU_ERR_MODULE_NOT_CONNECTED;
	}

	m_deviceOpen = true;
	m_connectedMod = hMod;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUModuleDisconnect(UNUM32 hMod)
{
	std::lock_guard<std::mutex> lock(g_apiLock);
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	LOGGER.logInfo("PDUModuleDisconnect", "hMod %u", hMod);

	T_PDU_ERROR ret = PDU_STATUS_NOERROR;
	if (m_deviceOpen && _PassThruClose != nullptr)
	{
		long ptret = _PassThruClose(m_deviceID);
		if (ptret != STATUS_NOERROR)
		{
			LOGGER.logWarn("PDUModuleDisconnect", "_PassThruClose failed: %d", ptret);
			ret = PDU_ERR_MODULE_NOT_CONNECTED;
		}
	}

	// Always release the J2534 DLL so a different interface can be selected later.
	shim_unloadLibrary();
	m_deviceOpen = false;
	m_deviceID = 0;
	if (m_connectedMod == hMod || hMod == PDU_HANDLE_UNDEF)
	{
		m_connectedMod = PDU_HANDLE_UNDEF;
	}

	return ret;
}

T_PDU_ERROR __stdcall PDUGetTimestamp(UNUM32 hMod, UNUM32* pTimestamp)
{
	if (pTimestamp == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::steady_clock::now() - m_constructTime);
	*pTimestamp = static_cast<UNUM32>(elapsed.count());
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUIoCtl(UNUM32 hMod, UNUM32 hCLL, UNUM32 IoCtlCommandId, PDU_DATA_ITEM* pInputData, PDU_DATA_ITEM** pOutputData)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pOutputData != nullptr)
	{
		*pOutputData = nullptr;
	}

	ObjectInfo ioctl;
	if (!LookupObject(IoCtlCommandId, ioctl) || ioctl.Type != PDU_OBJT_IO_CTRL)
	{
		return PDU_ERR_ID_NOT_SUPPORTED;
	}

	auto cll = FindCLL(hCLL);
	if (ioctl.Shortname == "PDU_IOCTL_READ_VBATT")
	{
		if (pOutputData == nullptr || _PassThruIoctl == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		if (GetConnectedModuleHandle() == PDU_HANDLE_UNDEF)
		{
			return PDU_ERR_MODULE_NOT_CONNECTED;
		}
		unsigned long volt = 0;
		long ptret = _PassThruIoctl(m_deviceID, READ_VBATT, nullptr, &volt);
		if (ptret != STATUS_NOERROR)
		{
			LOGGER.logWarn("PDUIoCtl", "_PassThruIoctl READ_VBATT failed: %d", ptret);
			return PDU_ERR_CABLE_UNKNOWN;
		}

		LOGGER.logInfo("PDUIoCtl", "VBATT %u", volt);
		*pOutputData = new PDU_DATA_ITEM;
		(*pOutputData)->ItemType = PDU_IT_IO_UNUM32;
		(*pOutputData)->pData = new UNUM32(volt);
		return PDU_STATUS_NOERROR;
	}

	// All remaining supported IOCTLs target a ComLogicalLink and do not produce output data.
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	if (pOutputData != nullptr && *pOutputData != nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	long cllret = STATUS_NOERROR;
	if (ioctl.Shortname == "PDU_IOCTL_CLEAR_MSG_FILTER")
	{
		cllret = cll->ClearMsgFilters();
	}
	else if (ioctl.Shortname == "PDU_IOCTL_STOP_MSG_FILTER")
	{
		if (pInputData == nullptr || pInputData->ItemType != PDU_IT_IO_UNUM32 || pInputData->pData == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		cllret = cll->StopMsgFilter(*static_cast<UNUM32*>(pInputData->pData));
	}
	else if (ioctl.Shortname == "PDU_IOCTL_START_MSG_FILTER")
	{
		if (pInputData == nullptr || pInputData->ItemType != PDU_IT_IO_FILTER || pInputData->pData == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		cllret = cll->StartMsgFilters(static_cast<PDU_IO_FILTER_LIST*>(pInputData->pData));
	}
	else if (ioctl.Shortname == "PDU_IOCTL_CLEAR_RX_QUEUE")
	{
		cll->ClearEventQueue();
		cllret = cll->ClearRxBuffer();
	}
	else if (ioctl.Shortname == "PDU_IOCTL_SET_EVENT_QUEUE_PROPERTIES")
	{
		if (pInputData == nullptr || pInputData->ItemType != PDU_IT_IO_EVENT_QUEUE_PROPERTY || pInputData->pData == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		auto* prop = static_cast<PDU_IO_EVENT_QUEUE_PROPERTY_DATA*>(pInputData->pData);
		cll->SetEventQueueProperties(prop->QueueSize, prop->QueueMode);
	}
	else if (ioctl.Shortname == "PDU_IOCTL_CLEAR_TX_QUEUE" ||
		ioctl.Shortname == "PDU_IOCTL_SUSPEND_TX_QUEUE" ||
		ioctl.Shortname == "PDU_IOCTL_RESUME_TX_QUEUE")
	{
		if (ioctl.Shortname == "PDU_IOCTL_CLEAR_TX_QUEUE")
		{
			cll->ClearCopQueue();
		}
		else
		{
			cll->SetTxQueueSuspended(ioctl.Shortname == "PDU_IOCTL_SUSPEND_TX_QUEUE");
		}
	}
	else
	{
		return PDU_ERR_ID_NOT_SUPPORTED;
	}

	LOGGER.logInfo("PDUIoCtl", "hMod %u, hCLL %u, IoCtlCommandId %u (%s), ret %d",
		hMod, hCLL, IoCtlCommandId, ioctl.Shortname.c_str(), cllret);

	return (cllret == STATUS_NOERROR) ? PDU_STATUS_NOERROR : PDU_ERR_FCT_FAILED;
}

T_PDU_ERROR __stdcall PDUGetVersion(UNUM32 hMod, PDU_VERSION_DATA* pVersionData)
{
	if (pVersionData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	memset(pVersionData, 0, sizeof(*pVersionData));
	strncpy_s(pVersionData->VendorName, sizeof(pVersionData->VendorName), "github.com/JohnJocke", _TRUNCATE);
	strncpy_s(pVersionData->HwName, sizeof(pVersionData->HwName), "J2534 D-PDU", _TRUNCATE);
	strncpy_s(pVersionData->FwName, sizeof(pVersionData->FwName), "J2534 D-PDU", _TRUNCATE);
	strncpy_s(pVersionData->PDUApiSwName, sizeof(pVersionData->PDUApiSwName), BUILD_VERSION, _TRUNCATE);
	pVersionData->HwSerialNumber = 0x12345678;
	pVersionData->MVCI_Part1StandardVersion = 0x02020200;
	pVersionData->MVCI_Part2StandardVersion = 0x02020200;

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetStatus(UNUM32 hMod, UNUM32 hCLL, UNUM32 hCoP, T_PDU_STATUS* pStatusCode, UNUM32* pTimestamp, UNUM32* pExtraInfo)
{
	if (pStatusCode == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	T_PDU_ERROR ret = PDU_STATUS_NOERROR;
	T_PDU_STATUS status = PDU_MODST_NOT_AVAIL;

	if (hCLL == PDU_HANDLE_UNDEF && hCoP == PDU_HANDLE_UNDEF)
	{
		status = (GetConnectedModuleHandle() != PDU_HANDLE_UNDEF) ? PDU_MODST_READY : PDU_MODST_AVAIL;
	}
	else
	{
		auto cll = FindCLL(hCLL);
		if (cll == nullptr)
		{
			status = (hCoP == PDU_HANDLE_UNDEF) ? PDU_MODST_NOT_AVAIL : PDU_COPST_FINISHED;
			ret = PDU_ERR_INVALID_HANDLE;
		}
		else if (hCoP == PDU_HANDLE_UNDEF)
		{
			ret = cll->GetStatus(status);
		}
		else
		{
			ret = cll->GetStatus(hCoP, status);
		}
	}

	*pStatusCode = status;
	if (pExtraInfo != nullptr)
	{
		*pExtraInfo = 0;
	}
	if (pTimestamp != nullptr)
	{
		*pTimestamp = 0;
	}

	LOGGER.logInfo("PDUGetStatus", " hMod: %u, hCll: %u, hCoP: %u, StatusCode 0x%x, ret 0x%x", hMod, hCLL, hCoP, status, ret);
	return ret;
}

T_PDU_ERROR __stdcall PDUGetLastError(UNUM32 hMod, UNUM32 hCLL, T_PDU_ERR_EVT* pErrorCode, UNUM32* phCoP, UNUM32* pTimestamp, UNUM32* pExtraErrorInfo)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	T_PDU_ERR_EVT err = PDU_ERR_EVT_NOERROR;
	if (hCLL != PDU_HANDLE_UNDEF)
	{
		auto cll = FindCLL(hCLL);
		if (cll == nullptr)
		{
			return PDU_ERR_INVALID_HANDLE;
		}
		err = cll->GetLastError();
	}

	if (pErrorCode != nullptr)
	{
		*pErrorCode = err;
	}
	if (phCoP != nullptr)
	{
		*phCoP = PDU_HANDLE_UNDEF;
	}
	if (pTimestamp != nullptr)
	{
		*pTimestamp = 0;
	}
	if (pExtraErrorInfo != nullptr)
	{
		*pExtraErrorInfo = 0;
	}

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetResourceStatus(PDU_RSC_STATUS_ITEM* pResourceStatus)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pResourceStatus == nullptr || pResourceStatus->ItemType != PDU_IT_RSC_STATUS ||
		(pResourceStatus->NumEntries > 0 && pResourceStatus->pResourceStatusData == nullptr))
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (GetConnectedModuleHandle() == PDU_HANDLE_UNDEF)
	{
		return PDU_ERR_MODULE_NOT_CONNECTED;
	}

	for (UNUM32 i = 0; i < pResourceStatus->NumEntries; ++i)
	{
		// Single J2534 channel per module: resource is in use when any CLL exists.
		bool inUse = false;
		{
			std::lock_guard<std::mutex> lock(g_apiLock);
			inUse = !m_commChannels.empty();
		}
		pResourceStatus->pResourceStatusData[i].ResourceStatus = inUse ? 0x01 : 0x00;
	}

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUCreateComLogicalLink(UNUM32 hMod, PDU_RSC_DATA* pRscData, UNUM32 resourceId, void* pCllTag, UNUM32* phCLL, PDU_FLAG_DATA* pCllCreateFlag)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pRscData == nullptr || phCLL == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (pRscData->NumPinData > 0 && pRscData->pDLCPinData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (pCllCreateFlag != nullptr && pCllCreateFlag->NumFlagBytes > 0 && pCllCreateFlag->pFlagData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (GetConnectedModuleHandle() == PDU_HANDLE_UNDEF)
	{
		return PDU_ERR_MODULE_NOT_CONNECTED;
	}

	UNUM32 idx = 0;
	Protocol protocol = CLL_ISO14230;
	ObjectInfo protoObj;
	if (LookupObject(pRscData->ProtocolId, protoObj))
	{
		std::string lower = protoObj.Shortname;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		if (lower.find("iso_14230") != std::string::npos || lower.find("iso14230") != std::string::npos)
		{
			protocol = CLL_ISO14230;
		}
		else if (lower.find("iso_9141") != std::string::npos || lower.find("iso9141") != std::string::npos)
		{
			protocol = CLL_ISO9141;
		}
		else if (lower.find("kw82") != std::string::npos || lower.find("kw_uart") != std::string::npos)
		{
			protocol = CLL_KW82;
		}
		else if (lower.find("iso_15765") != std::string::npos || lower.find("iso15765") != std::string::npos)
		{
			protocol = CLL_ISO15765;
		}
		else if (lower.find("can") != std::string::npos || lower.find("iso_11898") != std::string::npos)
		{
			protocol = CLL_CAN;
		}

		LOGGER.logInfo("PDUCreateComLogicalLink", "Detected CLL Protocol %u, DPDU: %s", protocol, protoObj.Shortname.c_str());
	}

	bool rawMode = false;
	if (pCllCreateFlag != nullptr && pCllCreateFlag->NumFlagBytes > 0)
	{
		// CllCreateFlag byte 0, bit 7 = RawMode (ISO 22900-2 D.2.3)
		rawMode = (pCllCreateFlag->pFlagData[0] & 0x80) != 0;
		LOGGER.logInfo("PDUCreateComLogicalLink", "    FlagData 0x%x (RawMode=%u)", pCllCreateFlag->pFlagData[0], rawMode);
	}

	// Do not hold g_apiLock while constructing ComLogicalLink: InitDefaultComParams()
	// resolves ComParam names via GetPduObjectShortname(), which locks g_apiLock.
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		idx = m_nextCllHandle++;
	}
	auto cll = std::make_shared<ComLogicalLink>(hMod, idx, m_deviceID, protocol, pCllTag, rawMode,
		pRscData->pDLCPinData, pRscData->NumPinData);
	cll->RegisterEventCallback(&DispatchPduEvent);
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		m_commChannels.insert({ idx, cll });
		m_cllTags[idx] = pCllTag;
	}

	*phCLL = idx;

	LOGGER.logInfo("PDUCreateComLogicalLink", "hMod %u, BusTypeId %u, ProtocolId %u, ResourceId %u, NumPinData %u, phCLL %u",
		hMod, pRscData->BusTypeId, pRscData->ProtocolId, resourceId, pRscData->NumPinData, *phCLL);

	for (UNUM32 i = 0; i < pRscData->NumPinData; ++i)
	{
		LOGGER.logInfo("PDUCreateComLogicalLink", "    DLCPinNumber %u, DLCPinTypeId 0x%x", pRscData->pDLCPinData[i].DLCPinNumber, pRscData->pDLCPinData[i].DLCPinTypeId);
	}

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUDestroyComLogicalLink(UNUM32 hMod, UNUM32 hCLL)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}

	LOGGER.logInfo("PDUDestroyComLogicalLink", "hMod %u, hCLL %u", hMod, hCLL);

	std::shared_ptr<ComLogicalLink> cll;
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		auto it = m_commChannels.find(hCLL);
		if (it == m_commChannels.end())
		{
			return PDU_ERR_INVALID_HANDLE;
		}
		cll = it->second;
		m_commChannels.erase(it);
		m_cllTags.erase(hCLL);
		m_cllCallbacks.erase(hCLL);
	}

	cll->Disconnect();
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUConnect(UNUM32 hMod, UNUM32 hCLL)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}

	long cllret = cll->Connect();
	if (cllret != STATUS_NOERROR)
	{
		LOGGER.logError("PDUConnect", "hMod %u, hCLL %u, failed: %d", hMod, hCLL, cllret);
		return (cllret == ERR_CHANNEL_IN_USE) ? PDU_ERR_CLL_CONNECTED : PDU_ERR_FCT_FAILED;
	}
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUDisconnect(UNUM32 hMod, UNUM32 hCLL)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}

	long cllret = cll->Disconnect();
	if (cllret != STATUS_NOERROR)
	{
		LOGGER.logError("PDUDisconnect", "hMod %u, hCLL %u, failed: %d", hMod, hCLL, cllret);
		return PDU_ERR_FCT_FAILED;
	}
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDULockResource(UNUM32 hMod, UNUM32 hCLL, UNUM32 LockMask)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	return cll->LockPduResource(LockMask);
}

T_PDU_ERROR __stdcall PDUUnlockResource(UNUM32 hMod, UNUM32 hCLL, UNUM32 LockMask)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	return cll->UnlockPduResource(LockMask);
}

T_PDU_ERROR __stdcall PDUGetComParam(UNUM32 hMod, UNUM32 hCLL, UNUM32 ParamId, PDU_PARAM_ITEM** pParamItem)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pParamItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pParamItem = nullptr;

	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	LOGGER.logInfo("PDUGetComParam", "hMod %u, hCLL %u, ParamId 0x%x", hMod, hCLL, ParamId);
	return cll->GetComParam(ParamId, pParamItem);
}

T_PDU_ERROR __stdcall PDUSetComParam(UNUM32 hMod, UNUM32 hCLL, PDU_PARAM_ITEM* pParamItem)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pParamItem == nullptr || pParamItem->pComParamData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	LOGGER.logInfo("PDUSetComParam", "hMod %u, hCLL %u, ComParamId 0x%x, ComParamClass %u, ComParamDataType %u",
		hMod, hCLL, pParamItem->ComParamId, pParamItem->ComParamClass, pParamItem->ComParamDataType);
	return cll->SetComParam(pParamItem);
}

T_PDU_ERROR __stdcall PDUStartComPrimitive(UNUM32 hMod, UNUM32 hCLL, UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, UNUM32* phCoP)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (phCoP == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*phCoP = PDU_HANDLE_UNDEF;

	if (CoPDataSize > 0 && pCoPData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	if (CoPType != PDU_COPT_STARTCOMM && CoPType != PDU_COPT_STOPCOMM &&
		CoPType != PDU_COPT_SENDRECV && CoPType != PDU_COPT_DELAY &&
		CoPType != PDU_COPT_UPDATEPARAM && CoPType != PDU_COPT_RESTORE_PARAM)
	{
		return PDU_ERR_ID_NOT_SUPPORTED;
	}
	if (pCopCtrlData != nullptr)
	{
		if (pCopCtrlData->NumPossibleExpectedResponses > 0 && pCopCtrlData->pExpectedResponseArray == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		if (pCopCtrlData->TxFlag.NumFlagBytes > 0 && pCopCtrlData->TxFlag.pFlagData == nullptr)
		{
			return PDU_ERR_INVALID_PARAMETERS;
		}
		for (UNUM32 i = 0; i < pCopCtrlData->NumPossibleExpectedResponses; ++i)
		{
			const PDU_EXP_RESP_DATA& exp = pCopCtrlData->pExpectedResponseArray[i];
			if (exp.NumMaskPatternBytes > 0 && (exp.pMaskData == nullptr || exp.pPatternData == nullptr))
			{
				return PDU_ERR_INVALID_PARAMETERS;
			}
			if (exp.NumUniqueRespIds > 0 && exp.pUniqueRespIds == nullptr)
			{
				return PDU_ERR_INVALID_PARAMETERS;
			}
		}
	}

	LOGGER.logInfo("PDUStartComPrimitive", "hMod %u, hCLL %u, CoPType 0x%x, CoPDataSize %u, pCoPData %p, pCopCtrlData %p",
		hMod, hCLL, CoPType, CoPDataSize, pCoPData, pCopCtrlData);

	if (CoPDataSize > 0 && pCoPData != nullptr)
	{
		LOGGER.logTraffic("TX", pCoPData, CoPDataSize);
		std::stringstream ss;
		ss << "CoPData: ";
		for (UNUM32 i = 0; i < CoPDataSize; ++i)
		{
			ss << std::hex << (int)pCoPData[i] << " ";
		}
		LOGGER.logInfo("PDUStartComPrimitive", ss.str().c_str());
	}

	if (pCopCtrlData != nullptr)
	{
		LOGGER.logInfo("PDUStartComPrimitive", "    Time %u, NumSendCycles %d, NumReceiveCycles %d, TempParamUpdate %u, NumPossibleExpectedResponses %u, TxFlag.NumFlagBytes %u",
			pCopCtrlData->Time, pCopCtrlData->NumSendCycles, pCopCtrlData->NumReceiveCycles, pCopCtrlData->TempParamUpdate, pCopCtrlData->NumPossibleExpectedResponses, pCopCtrlData->TxFlag.NumFlagBytes);

		if (pCopCtrlData->NumPossibleExpectedResponses > 0)
		{
			PDU_EXP_RESP_DATA respData = pCopCtrlData->pExpectedResponseArray[0];
			LOGGER.logInfo("PDUStartComPrimitive", "    ResponseType %u, AcceptanceId %u, NumMaskPatternBytes %u, NumUniqueRespIds %u",
				respData.ResponseType, respData.AcceptanceId, respData.NumMaskPatternBytes, respData.NumUniqueRespIds);
		}

		if (pCopCtrlData->TxFlag.NumFlagBytes >= 4)
		{
			LOGGER.logInfo("PDUStartComPrimitive", "    pFlagData[0] 0x%x, pFlagData[1] 0x%x, pFlagData[2] 0x%x, pFlagData[3] 0x%x",
				pCopCtrlData->TxFlag.pFlagData[0], pCopCtrlData->TxFlag.pFlagData[1], pCopCtrlData->TxFlag.pFlagData[2], pCopCtrlData->TxFlag.pFlagData[3]);
		}
		else if (pCopCtrlData->TxFlag.NumFlagBytes > 0)
		{
			LOGGER.logInfo("PDUStartComPrimitive", "    TxFlag.NumFlagBytes %u (short flag array)", pCopCtrlData->TxFlag.NumFlagBytes);
		}
	}

	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}

	T_PDU_STATUS state = PDU_CLLST_OFFLINE;
	cll->GetStatus(state);
	if (state == PDU_CLLST_OFFLINE)
	{
		return PDU_ERR_CLL_NOT_CONNECTED;
	}

	UNUM32 handle = cll->StartComPrimitive(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag);
	if (handle == 0)
	{
		return PDU_ERR_FCT_FAILED;
	}
	*phCoP = handle;

	LOGGER.logInfo("PDUStartComPrimitive", "Started hCop %u", *phCoP);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUCancelComPrimitive(UNUM32 hMod, UNUM32 hCLL, UNUM32 hCoP)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_INVALID_HANDLE;
	}
	LOGGER.logInfo("PDUCancelComPrimitive", "hMod %u, hCLL %u, hCoP %u", hMod, hCLL, hCoP);
	return cll->Cancel(hCoP);
}

T_PDU_ERROR __stdcall PDUGetEventItem(UNUM32 hMod, UNUM32 hCLL, PDU_EVENT_ITEM** pEventItem)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pEventItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pEventItem = nullptr;

	auto cll = FindCLL(hCLL);
	if (cll == nullptr)
	{
		return PDU_ERR_EVENT_QUEUE_EMPTY;
	}

	bool cllret = cll->GetEvent(*pEventItem);
	T_PDU_ERROR ret = cllret ? PDU_STATUS_NOERROR : PDU_ERR_EVENT_QUEUE_EMPTY;
	LOGGER.logInfo("PDUGetEventItem", "hMod %u, hCLL %u, pEvt %p, ret %u", hMod, hCLL, *pEventItem, ret);
	return ret;
}

T_PDU_ERROR __stdcall PDUDestroyItem(PDU_ITEM* pItem)
{
	if (pItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	switch (pItem->ItemType)
	{
	case PDU_IT_IO_UNUM32:
	{
		auto* pIt = reinterpret_cast<PDU_DATA_ITEM*>(pItem);
		delete static_cast<UNUM32*>(pIt->pData);
		delete pIt;
		break;
	}
	case PDU_IT_PARAM:
	{
		auto* pIt = reinterpret_cast<PDU_PARAM_ITEM*>(pItem);
		delete[] static_cast<UNUM8*>(pIt->pComParamData);
		pIt->pComParamData = nullptr;
		delete pIt;
		break;
	}
	case PDU_IT_MODULE_ID:
	{
		auto* pIt = reinterpret_cast<PDU_MODULE_ITEM*>(pItem);
		if (pIt->pModuleData != nullptr)
		{
			for (UNUM32 i = 0; i < pIt->NumEntries; ++i)
			{
				delete[] pIt->pModuleData[i].pVendorModuleName;
				delete[] pIt->pModuleData[i].pVendorAdditionalInfo;
			}
			delete[] pIt->pModuleData;
		}
		delete pIt;
		break;
	}
	case PDU_IT_RSC_ID:
	{
		auto* pIt = reinterpret_cast<PDU_RSC_ID_ITEM*>(pItem);
		if (pIt->pResourceIdDataArray != nullptr)
		{
			for (UNUM32 i = 0; i < pIt->NumModules; ++i)
			{
				delete[] pIt->pResourceIdDataArray[i].pResourceIdArray;
			}
			delete[] pIt->pResourceIdDataArray;
		}
		delete pIt;
		break;
	}
	case PDU_IT_RSC_CONFLICT:
	{
		auto* pIt = reinterpret_cast<PDU_RSC_CONFLICT_ITEM*>(pItem);
		delete[] pIt->pRscConflictData;
		delete pIt;
		break;
	}
	case PDU_IT_STATUS:
	case PDU_IT_INFO:
	{
		auto* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
		if (pIt->ItemType == PDU_IT_STATUS)
		{
			delete reinterpret_cast<PDU_STATUS_DATA*>(pIt->pData);
		}
		else
		{
			delete reinterpret_cast<PDU_INFO_DATA*>(pIt->pData);
		}
		delete pIt;
		break;
	}
	case PDU_IT_ERROR:
	{
		auto* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
		delete reinterpret_cast<PDU_ERROR_DATA*>(pIt->pData);
		delete pIt;
		break;
	}
	case PDU_IT_RESULT:
	{
		auto* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
		if (pIt->pData != nullptr)
		{
			auto* pData = reinterpret_cast<PDU_RESULT_DATA*>(pIt->pData);
			delete[] pData->pDataBytes;
			if (pData->pExtraInfo != nullptr)
			{
				delete[] pData->pExtraInfo->pHeaderBytes;
				delete[] pData->pExtraInfo->pFooterBytes;
				delete pData->pExtraInfo;
			}
			delete pData;
		}
		delete pIt;
		break;
	}
	default:
		LOGGER.logWarn("PDUDestroyItem", "Unhandled pItem %p, ItemType 0x%x", pItem, pItem->ItemType);
		return PDU_ERR_INVALID_PARAMETERS;
	}

	LOGGER.logInfo("PDUDestroyItem", "Deleted item %p, ItemType 0x%x", pItem, pItem->ItemType);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDURegisterEventCallback(UNUM32 hMod, UNUM32 hCLL, CALLBACKFNC EventCallbackFunction)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	LOGGER.logInfo("PDURegisterEventCallback", "hMod %u, hCLL %u, cb %p", hMod, hCLL, (void*)EventCallbackFunction);

	std::lock_guard<std::mutex> lock(g_apiLock);
	if (hCLL != PDU_HANDLE_UNDEF)
	{
		auto it = m_commChannels.find(hCLL);
		if (it == m_commChannels.end())
		{
			return PDU_ERR_INVALID_HANDLE;
		}
		T_PDU_STATUS state = PDU_CLLST_OFFLINE;
		it->second->GetStatus(state);
		if (EventCallbackFunction != nullptr && state != PDU_CLLST_OFFLINE)
		{
			return PDU_ERR_CLL_CONNECTED;
		}
		if (EventCallbackFunction != nullptr)
		{
			m_cllCallbacks[hCLL] = EventCallbackFunction;
		}
		else
		{
			m_cllCallbacks.erase(hCLL);
		}
	}
	else if (hMod != PDU_HANDLE_UNDEF)
	{
		if (hMod != m_connectedMod)
		{
			return PDU_ERR_INVALID_HANDLE;
		}
		m_moduleCallback = EventCallbackFunction;
		m_moduleTag = m_cllTags.empty() ? nullptr : m_cllTags.begin()->second;
	}
	else
	{
		m_systemCallback = EventCallbackFunction;
	}

	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetObjectId(T_PDU_OBJT pduObjectType, CHAR8* pShortname, UNUM32* pPduObjectId)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pShortname == nullptr || pPduObjectId == nullptr || !IsValidObjectType(pduObjectType))
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	*pPduObjectId = RegisterPduObject(pduObjectType, pShortname);
	LOGGER.logInfo("PDUGetObjectId", "pduObjectType %d, pShortname %s, pPduObjectId %u", (int)pduObjectType, pShortname, *pPduObjectId);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetModuleIds(PDU_MODULE_ITEM** pModuleIdList)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pModuleIdList == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	std::vector<cPassThruInfo> list;
	UNUM32 connectedMod = PDU_HANDLE_UNDEF;
	{
		std::lock_guard<std::mutex> lock(g_apiLock);
		list = m_registryList;
		connectedMod = m_connectedMod;
	}

	auto* item = new PDU_MODULE_ITEM;
	item->ItemType = PDU_IT_MODULE_ID;
	item->NumEntries = static_cast<UNUM32>(list.size());
	item->pModuleData = (item->NumEntries > 0) ? new PDU_MODULE_DATA[item->NumEntries] : nullptr;

	UNUM32 idx = 0;
	for (const auto& iface : list)
	{
		std::string nameStr = ToUtf8(iface.Name);
		auto* name = new CHAR8[nameStr.size() + 1];
		memcpy(name, nameStr.c_str(), nameStr.size() + 1);

		const char* additional = "ConnectionType = 'J2534'";
		auto* info = new CHAR8[strlen(additional) + 1];
		memcpy(info, additional, strlen(additional) + 1);

		item->pModuleData[idx].ModuleTypeId = 1;
		item->pModuleData[idx].hMod = idx;
		item->pModuleData[idx].pVendorModuleName = name;
		item->pModuleData[idx].pVendorAdditionalInfo = info;
		item->pModuleData[idx].ModuleStatus = (idx == connectedMod) ? PDU_MODST_READY : PDU_MODST_AVAIL;
		LOGGER.logInfo("PDUGetModuleIds", "Interface %u: %s (%s)", idx, name, ToUtf8(iface.FunctionLibrary).c_str());
		++idx;
	}

	*pModuleIdList = item;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetResourceIds(UNUM32 hMod, PDU_RSC_DATA* pResourceIdData, PDU_RSC_ID_ITEM** pResourceIdList)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pResourceIdData == nullptr || pResourceIdList == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pResourceIdList = nullptr;

	auto* item = new PDU_RSC_ID_ITEM;
	item->ItemType = PDU_IT_RSC_ID;
	item->NumModules = 1;
	item->pResourceIdDataArray = new PDU_RSC_ID_ITEM_DATA[1];
	item->pResourceIdDataArray[0].hMod = hMod;
	item->pResourceIdDataArray[0].NumIds = 1;
	item->pResourceIdDataArray[0].pResourceIdArray = new UNUM32[1];
	item->pResourceIdDataArray[0].pResourceIdArray[0] = pResourceIdData->ProtocolId;

	*pResourceIdList = item;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetConflictingResources(UNUM32 resourceId, PDU_MODULE_ITEM* pInputModuleList, PDU_RSC_CONFLICT_ITEM** pOutputConflictList)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pOutputConflictList == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pOutputConflictList = nullptr;

	auto* item = new PDU_RSC_CONFLICT_ITEM;
	item->ItemType = PDU_IT_RSC_CONFLICT;
	item->NumEntries = 0;
	item->pRscConflictData = nullptr;
	*pOutputConflictList = item;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR __stdcall PDUGetUniqueRespIdTable(UNUM32 hMod, UNUM32 hCLL, PDU_UNIQUE_RESP_ID_TABLE_ITEM** pUniqueRespIdTable)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	if (pUniqueRespIdTable == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pUniqueRespIdTable = nullptr;
	return PDU_ERR_ID_NOT_SUPPORTED;
}

T_PDU_ERROR __stdcall PDUSetUniqueRespIdTable(UNUM32 hMod, UNUM32 hCLL, PDU_UNIQUE_RESP_ID_TABLE_ITEM* pUniqueRespIdTable)
{
	if (!m_constructed)
	{
		return PDU_ERR_PDUAPI_NOT_CONSTRUCTED;
	}
	return PDU_ERR_ID_NOT_SUPPORTED;
}
