#include "pch.h"
#include "ComLogicalLink.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"
#include "Logger.h"
#include "pdu_api.h"
#include "dpdu.h"

#include "ComPrimitive.h"
#include "CANComPrimitive.h"
#include "ISO14230ComPrimitive.h"
#include "ISO9141ComPrimitive.h"
#include "ISO15765ComPrimitive.h"
#include "KW82ComPrimitive.h"
#include "DelayComPrimitive.h"

#include <thread>
#include <string>
#include <sstream>
#include <chrono>
#include <algorithm>

namespace
{
	void DestroyEventItem(PDU_EVENT_ITEM* pEvt)
	{
		if (pEvt != nullptr)
		{
			PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
		}
	}

	T_PDU_ERR_EVT MapJ2534Error(long ret)
	{
		switch (ret)
		{
		case ERR_TIMEOUT:
		case ERR_BUFFER_EMPTY:
			return PDU_ERR_EVT_RX_TIMEOUT;
		case ERR_INVALID_MSG:
			return PDU_ERR_EVT_FRAME_STRUCT;
		default:
			return PDU_ERR_EVT_TX_ERROR;
		}
	}

	// Shared J2534 channel registrations for CLLs requesting the same J1962 pin mapping.
	struct SharedChannel
	{
		unsigned long ChannelId;
		unsigned long J1962Pins;
		unsigned long Baud;
		Protocol Protocol;
		int RefCount;
	};
	std::mutex g_channelShareLock;
	std::vector<SharedChannel> g_sharedChannels;
}

ComLogicalLink::ComLogicalLink(UNUM32 hMod, UNUM32 hCLL, unsigned long deviceID, enum Protocol protocol,
	void* pCllTag, bool rawMode, const PDU_PIN_DATA* pPins, UNUM32 numPins) :
	m_eventCallbackFnc(nullptr),
	m_running(false),
	m_eventQueueLimit(0),
	m_eventQueueMode(PDU_QUE_UNLIMITED),
	m_txSuspended(false),
	m_lockMask(0),
	m_flowControlFilterId(0),
	m_hMod(hMod),
	m_hCLL(hCLL),
	m_pCllTag(pCllTag),
	m_rawMode(rawMode),
	m_status(PDU_CLLST_OFFLINE),
	m_lastError(PDU_ERR_EVT_NOERROR),
	m_protocol(protocol),
	m_j1962Pins(0),
	m_usePinSelect(false),
	m_deviceID(deviceID),
	m_protocolID(0),
	m_j2534ProtocolID(0),
	m_channelID(0),
	m_channelShared(false)
{
	if (pPins != nullptr && numPins > 0)
	{
		m_pins.assign(pPins, pPins + numPins);
	}

	// ISO 22900-2 PINTYPE values observed from Tech2Win:
	// 0x50 = HI, 0x51 = LOW, 0x55 = SINGLE.
	UNUM32 hiPin = 0, loPin = 0, singlePin = 0;
	for (const auto& pin : m_pins)
	{
		if (pin.DLCPinTypeId == 0x50)
		{
			hiPin = pin.DLCPinNumber;
		}
		else if (pin.DLCPinTypeId == 0x51)
		{
			loPin = pin.DLCPinNumber;
		}
		else if (pin.DLCPinTypeId == 0x55)
		{
			singlePin = pin.DLCPinNumber;
		}
	}

	if (m_protocol == CLL_CAN || m_protocol == CLL_ISO15765)
	{
		if (singlePin != 0)
		{
			// Single-wire CAN (e.g. pin 1 / GMLAN).
			m_j1962Pins = (singlePin << 8);
			m_usePinSelect = true;
		}
		else if (hiPin != 0 && loPin != 0)
		{
			// Dual-wire CAN on arbitrary pin pair (6/14, 3/11, 12/13, ...).
			m_j1962Pins = (hiPin << 8) | loPin;
			m_usePinSelect = true;
		}
	}
	else if (m_protocol == CLL_ISO14230 || m_protocol == CLL_ISO9141 || m_protocol == CLL_KW82)
	{
		// K-Line on a non-default pin (default J2534-1 K-line is pin 7).
		UNUM32 kPin = m_pins.empty() ? 0 : m_pins.front().DLCPinNumber;
		if (kPin != 0 && kPin != 7)
		{
			m_j1962Pins = (kPin << 8);
			m_usePinSelect = true;
		}
	}

	switch (protocol)
	{
	case CLL_ISO14230:
		m_protocolID = ISO14230;
		break;
	case CLL_ISO9141:
		m_protocolID = ISO9141;
		break;
	case CLL_KW82:
		m_protocolID = ISO9141;
		break;
	case CLL_CAN:
		m_protocolID = CAN;
		break;
	case CLL_ISO15765:
		m_protocolID = ISO15765;
		break;
	default:
		m_protocolID = 0;
		break;
	}
	m_j2534ProtocolID = m_protocolID;

	InitDefaultComParams();
}

ComLogicalLink::~ComLogicalLink()
{
	Disconnect();
}

std::string ComLogicalLink::ComParamKey(UNUM32 id)
{
	std::string name;
	if (GetPduObjectShortname(id, name))
	{
		return name;
	}
	return "#" + std::to_string(id);
}

UNUM32 ComLogicalLink::GetParam(const std::map<std::string, UNUM32>& buffer, const std::string& name, UNUM32 def)
{
	auto it = buffer.find(name);
	return (it != buffer.end()) ? it->second : def;
}

void ComLogicalLink::InitDefaultComParams()
{
	const UNUM32 defaultBaud = (m_protocol == CLL_KW82) ? 8192 :
		((m_protocol == CLL_CAN || m_protocol == CLL_ISO15765) ? 500000 : 10400);

	// ISO 22900-2 ComParam defaults keyed by ODX/MDF shortname.
	m_activeComParams["CP_P1Max"] = 50;
	m_activeComParams["CP_P2Min"] = 25;
	m_activeComParams["CP_P2Max"] = 5000;
	m_activeComParams["CP_P3Min"] = 50;
	m_activeComParams["CP_P3Max"] = 5000;
	m_activeComParams["CP_P4Min"] = 5;
	m_activeComParams["CP_P4Max"] = 20;

	m_activeComParams["CP_Baudrate"] = defaultBaud;
	m_activeComParams["CP_ISO15765_BS"] = 0;
	m_activeComParams["CP_ISO15765_STmin"] = 0;
	m_activeComParams["CP_ISO15765_BS_TX"] = 0;
	m_activeComParams["CP_ISO15765_STMIN_TX"] = 0;

	// W0..W4 J2534 timing config defaults (milliseconds).
	m_activeComParams[ComParamKey(0x30)] = 300;
	m_activeComParams[ComParamKey(0x31)] = 300;
	m_activeComParams[ComParamKey(0x32)] = 300;
	m_activeComParams[ComParamKey(0x33)] = 300;
	m_activeComParams[ComParamKey(0x34)] = 300;

	// Legacy numeric ComParam IDs used by the unit tests (when no object name is registered).
	m_activeComParams[ComParamKey(0x10)] = 0;
	m_activeComParams[ComParamKey(0x11)] = 0;
	m_activeComParams[ComParamKey(0x12)] = 100;
	m_activeComParams[ComParamKey(0x13)] = 0;
	m_activeComParams[ComParamKey(0x20)] = 500000;

	m_workingComParams = m_activeComParams;
}

void ComLogicalLink::CopyWorkingToActive()
{
	std::lock_guard<std::mutex> lock(m_paramLock);
	m_activeComParams = m_workingComParams;
}

void ComLogicalLink::CopyActiveToWorking()
{
	std::lock_guard<std::mutex> lock(m_paramLock);
	m_workingComParams = m_activeComParams;
}

T_PDU_ERROR ComLogicalLink::GetComParam(UNUM32 paramId, PDU_PARAM_ITEM** pParamItem)
{
	if (pParamItem == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}
	*pParamItem = nullptr;

	std::string key = ComParamKey(paramId);
	UNUM32 value = 0;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		auto it = m_workingComParams.find(key);
		if (it == m_workingComParams.end())
		{
			return PDU_ERR_COMPARAM_NOT_SUPPORTED;
		}
		value = it->second;
	}

	// PDU_PARAM_ITEM is freed by PDUDestroyItem (PDU_IT_PARAM), which deletes[] pComParamData.
	auto* data = new UNUM8[sizeof(UNUM32)];
	memcpy(data, &value, sizeof(value));

	auto* item = new PDU_PARAM_ITEM;
	item->ItemType = PDU_IT_PARAM;
	item->ComParamId = paramId;
	item->ComParamClass = PDU_PC_COM;
	item->ComParamDataType = PDU_PT_UNUM32;
	item->pComParamData = data;

	LOGGER.logInfo("ComLogicalLink/GetComParam", "ParamId 0x%x (%s) = %u", paramId, key.c_str(), value);
	*pParamItem = item;
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::SetComParam(PDU_PARAM_ITEM* pParamItem)
{
	if (pParamItem == nullptr || pParamItem->pComParamData == nullptr)
	{
		return PDU_ERR_INVALID_PARAMETERS;
	}

	UNUM32 value = 0;
	if (pParamItem->ComParamDataType == PDU_PT_UNUM32)
	{
		value = *static_cast<UNUM32*>(pParamItem->pComParamData);
	}
	else if (pParamItem->ComParamDataType == PDU_PT_UNUM16)
	{
		value = *static_cast<UNUM16*>(pParamItem->pComParamData);
	}
	else if (pParamItem->ComParamDataType == PDU_PT_UNUM8)
	{
		value = *static_cast<UNUM8*>(pParamItem->pComParamData);
	}
	else
	{
		return PDU_ERR_COMPARAM_NOT_SUPPORTED;
	}

	std::string key = ComParamKey(pParamItem->ComParamId);
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		m_workingComParams[key] = value;
	}

	LOGGER.logInfo("ComLogicalLink/SetComParam", "ParamId 0x%x (%s) = %u (working buffer)",
		pParamItem->ComParamId, key.c_str(), value);

	// Physical ComParams take effect on PDUConnect / PDU_COPT_UPDATEPARAM; do not push them to
	// the J2534 channel on every SetComParam while communication is running.
	return PDU_STATUS_NOERROR;
}

long ComLogicalLink::Connect()
{
	if (m_status.load() != PDU_CLLST_OFFLINE)
	{
		return ERR_CHANNEL_IN_USE;
	}

	// ISO 22900-2 Table 24: PDUConnect copies working ComParams into the active buffer.
	CopyWorkingToActive();

	UNUM32 baud = 0;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		UNUM32 defBaud = (m_protocol == CLL_KW82) ? 8192 :
			((m_protocol == CLL_CAN || m_protocol == CLL_ISO15765) ? 500000 : 10400);
		baud = GetParam(m_activeComParams, "CP_Baudrate", defBaud);
	}

	auto connectChannel = [&](bool usePinSelect) -> long
	{
		unsigned long proto = m_protocolID;
		unsigned long flags = 0;

		switch (m_protocol)
		{
		case CLL_ISO14230:
		case CLL_ISO9141:
		case CLL_KW82:
			proto = (usePinSelect && m_j1962Pins != 0)
				? ((m_protocol == CLL_ISO14230) ? ISO14230_PS : ISO9141_PS)
				: m_protocolID;
			flags = ISO9141_NO_CHECKSUM;
			break;
		case CLL_CAN:
		case CLL_ISO15765:
			if (usePinSelect && m_j1962Pins != 0)
			{
				bool singleWire = ((m_j1962Pins & 0xFF00) != 0) && ((m_j1962Pins & 0x00FF) == 0);
				if (m_protocol == CLL_ISO15765)
				{
					proto = singleWire ? SW_ISO15765_PS : ISO15765_PS;
				}
				else
				{
					proto = singleWire ? SW_CAN_PS : CAN_PS;
				}
				flags = 0;
			}
			else
			{
				proto = m_protocolID;
				flags = CAN_ID_BOTH;
			}
			break;
		default:
			return ERR_INVALID_PROTOCOL_ID;
		}

		long r = _PassThruConnect(m_deviceID, proto, flags, baud, &m_channelID);
		if (r != STATUS_NOERROR)
		{
			return r;
		}
		m_j2534ProtocolID = proto;

		// J2534-2 pin selection: J1962_PINS = (primary pin << 8) | secondary pin.
		if (usePinSelect && m_j1962Pins != 0)
		{
			SCONFIG cfg = { J1962_PINS, m_j1962Pins };
			SCONFIG_LIST configList = { 1, &cfg };
			for (int attempt = 0; attempt < 5; ++attempt)
			{
				r = _PassThruIoctl(m_channelID, SET_CONFIG, &configList, nullptr);
				if (r != ERR_PIN_IN_USE || attempt == 4)
				{
					break;
				}
				std::this_thread::sleep_for(std::chrono::milliseconds(50));
			}

			if (r == ERR_PIN_IN_USE)
			{
				// Multiple CLLs requesting the same pin pair (e.g. ISO15765 + ISO11898_RAW)
				// share one J2534 channel; each CLL only polls while it has active CoPs.
				std::lock_guard<std::mutex> lock(g_channelShareLock);
				for (auto& existing : g_sharedChannels)
				{
					bool sameBus = (existing.Protocol == m_protocol) ||
						((existing.Protocol == CLL_CAN || existing.Protocol == CLL_ISO15765) &&
							(m_protocol == CLL_CAN || m_protocol == CLL_ISO15765));
					if (existing.J1962Pins == m_j1962Pins && existing.Baud == baud && sameBus)
					{
						_PassThruDisconnect(m_channelID);
						m_channelID = existing.ChannelId;
						m_j2534ProtocolID = proto;
						++existing.RefCount;
						m_channelShared = true;
						LOGGER.logInfo("ComLogicalLink/Connect", "Sharing J2534 channel %u for J1962_PINS=0x%04x",
							m_channelID, m_j1962Pins);
						r = STATUS_NOERROR;
						break;
					}
				}
			}

			if (r != STATUS_NOERROR)
			{
				char err[256] = { 0 };
				if (_PassThruGetLastError != nullptr)
				{
					_PassThruGetLastError(err);
				}
				LOGGER.logWarn("ComLogicalLink/Connect", "SET_CONFIG J1962_PINS=0x%04x failed %u, %s", m_j1962Pins, r, err);
				_PassThruDisconnect(m_channelID);
				m_channelID = 0;
				return r;
			}

			if (!m_channelShared)
			{
				std::lock_guard<std::mutex> lock(g_channelShareLock);
				g_sharedChannels.push_back(SharedChannel{ m_channelID, m_j1962Pins, baud, m_protocol, 1 });
			}
			LOGGER.logInfo("ComLogicalLink/Connect", "J2534-2 pin config: J1962_PINS=0x%04x, ProtocolID=0x%x",
				m_j1962Pins, proto);
		}

		if (m_protocol == CLL_ISO15765 && !m_channelShared)
		{
			SetupIso15765();
		}
		return STATUS_NOERROR;
	};

	long ret = ERR_FAILED;
	if (m_usePinSelect)
	{
		ret = connectChannel(true);
		if (ret != STATUS_NOERROR)
		{
			LOGGER.logWarn("ComLogicalLink/Connect", "J2534-2 pin selection failed (%u), falling back to default pins", ret);
			ret = connectChannel(false);
		}
	}
	else
	{
		ret = connectChannel(false);
	}

	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		if (_PassThruGetLastError != nullptr)
		{
			_PassThruGetLastError(err);
		}
		LOGGER.logError("ComLogicalLink/Connect", "_PassThruConnect failed %u, %s", ret, err);
		m_channelID = 0;
		SetLastError(MapJ2534Error(ret));
		return ret;
	}

	m_running.store(true);
	m_runLoop = std::thread(&ComLogicalLink::run, this);

	ApplyJ2534Config();
	m_status.store(PDU_CLLST_ONLINE);

	auto* statusEvt = new PDU_EVENT_ITEM;
	statusEvt->hCop = PDU_HANDLE_UNDEF;
	statusEvt->ItemType = PDU_IT_STATUS;
	statusEvt->pCoPTag = nullptr;
	statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
	SignalEvent(statusEvt);

	return ret;
}

long ComLogicalLink::Disconnect()
{
	if (m_status.load() == PDU_CLLST_OFFLINE && !m_running.load() && m_channelID == 0)
	{
		return STATUS_NOERROR;
	}

	m_running.store(false);
	{
		std::lock_guard<std::mutex> lock(m_runMutex);
		m_runCv.notify_all();
	}

	// Cancel all CoPs (spec 9.4.17.2.1 d): emit CANCELLED for each active/queued CoP.
	std::vector<std::shared_ptr<ComPrimitive>> cops;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		cops = m_copQueue;
		m_copQueue.clear();
	}
	for (const auto& cop : cops)
	{
		PDU_EVENT_ITEM* evt = nullptr;
		cop->Cancel(evt);
		SignalEvent(evt);
		cop->Destroy();
	}

	if (m_runLoop.joinable())
	{
		m_runLoop.join();
	}

	if (!m_channelShared)
	{
		ClearMsgFilters();
	}

	m_status.store(PDU_CLLST_OFFLINE);
	auto* statusEvt = new PDU_EVENT_ITEM;
	statusEvt->hCop = PDU_HANDLE_UNDEF;
	statusEvt->ItemType = PDU_IT_STATUS;
	statusEvt->pCoPTag = nullptr;
	statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
	SignalEvent(statusEvt);

	long ret = STATUS_NOERROR;
	if (m_channelShared)
	{
		std::lock_guard<std::mutex> lock(g_channelShareLock);
		for (auto it = g_sharedChannels.begin(); it != g_sharedChannels.end(); ++it)
		{
			if (it->ChannelId == m_channelID)
			{
				if (--it->RefCount <= 0)
				{
					if (_PassThruDisconnect != nullptr)
					{
						ret = _PassThruDisconnect(m_channelID);
					}
					g_sharedChannels.erase(it);
				}
				break;
			}
		}
		m_channelShared = false;
	}
	else if (m_channelID != 0 && _PassThruDisconnect != nullptr)
	{
		ret = _PassThruDisconnect(m_channelID);
		if (ret != STATUS_NOERROR)
		{
			LOGGER.logWarn("ComLogicalLink/Disconnect", "_PassThruDisconnect failed %u", ret);
		}
		{
			std::lock_guard<std::mutex> lock(g_channelShareLock);
			g_sharedChannels.erase(
				std::remove_if(g_sharedChannels.begin(), g_sharedChannels.end(),
					[this](const SharedChannel& c) { return c.ChannelId == m_channelID; }),
				g_sharedChannels.end());
		}
	}
	m_channelID = 0;
	m_lockMask.store(0);
	return ret;
}

void ComLogicalLink::SetupIso15765()
{
	if (m_protocol != CLL_ISO15765)
	{
		return;
	}

	SCONFIG config[4];
	config[0].Parameter = ISO15765_BS;
	config[0].Value = 0;
	config[1].Parameter = ISO15765_STMIN;
	config[1].Value = 0;
	config[2].Parameter = BS_TX;
	config[2].Value = 0;
	config[3].Parameter = STMIN_TX;
	config[3].Value = 0;

	SCONFIG_LIST configList;
	configList.NumOfParams = 4;
	configList.ConfigPtr = config;

	long ret = _PassThruIoctl(m_channelID, SET_CONFIG, &configList, nullptr);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/SetupIso15765", "SET_CONFIG failed %u, %s", ret, err);
	}

	// J2534 requires the associated CAN protocol ID and identical DataSize/TxFlags
	// in all three filter messages (J2534-2: CAN_PS / SW_CAN_PS for _PS channels).
	// Zero mask/pattern matches any CAN ID and satisfies 11-bit filter ID limits (0..0x7FF).
	unsigned long filterProto = CAN;
	if (m_j2534ProtocolID == ISO15765_PS)
	{
		filterProto = CAN_PS;
	}
	else if (m_j2534ProtocolID == SW_ISO15765_PS)
	{
		filterProto = SW_CAN_PS;
	}
	PASSTHRU_MSG mask = { filterProto, 0, 0, 0, 4, 4, {0, 0, 0, 0} };
	PASSTHRU_MSG pattern = { filterProto, 0, 0, 0, 4, 4, {0, 0, 0, 0} };
	PASSTHRU_MSG flowControlMsg = { filterProto, 0, 0, 0, 4, 4, {0x30, 0x00, 0x00, 0x00} };

	m_flowControlFilterId = 0;
	ret = _PassThruStartMsgFilter(m_channelID, FLOW_CONTROL_FILTER, &mask, &pattern, &flowControlMsg, &m_flowControlFilterId);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/SetupIso15765", "FLOW_CONTROL_FILTER failed %u, %s", ret, err);
	}
	else
	{
		LOGGER.logInfo("ComLogicalLink/SetupIso15765", "ISO15765 configured with FLOW_CONTROL_FILTER (id=%u)", m_flowControlFilterId);
	}
}

long ComLogicalLink::ApplyJ2534Config()
{
	if (m_channelID == 0)
	{
		return ERR_INVALID_CHANNEL_ID;
	}

	std::map<std::string, UNUM32> params;
	{
		std::lock_guard<std::mutex> lock(m_paramLock);
		params = m_activeComParams;
	}

	const UNUM32 defaultBaud = (m_protocol == CLL_KW82) ? 8192 :
		((m_protocol == CLL_CAN || m_protocol == CLL_ISO15765) ? 500000 : 10400);

	SCONFIG config[8];
	int configCount = 0;

	config[configCount].Parameter = DATA_RATE;
	config[configCount].Value = GetParam(params, "CP_Baudrate", defaultBaud);
	++configCount;

	if (m_protocol == CLL_ISO15765)
	{
		config[configCount].Parameter = ISO15765_BS;
		config[configCount].Value = GetParam(params, "CP_ISO15765_BS", GetParam(params, ComParamKey(0x10), 0));
		++configCount;
		config[configCount].Parameter = ISO15765_STMIN;
		config[configCount].Value = GetParam(params, "CP_ISO15765_STmin", GetParam(params, ComParamKey(0x11), 0));
		++configCount;
		config[configCount].Parameter = BS_TX;
		config[configCount].Value = GetParam(params, "CP_ISO15765_BS_TX", GetParam(params, ComParamKey(0x12), 0));
		++configCount;
		config[configCount].Parameter = STMIN_TX;
		config[configCount].Value = GetParam(params, "CP_ISO15765_STMIN_TX", GetParam(params, ComParamKey(0x13), 0));
		++configCount;
	}

	if (m_protocol == CLL_ISO14230 || m_protocol == CLL_KW82 || m_protocol == CLL_ISO9141)
	{
		// W0..W4 timing config (kept on legacy keys for proven hardware compatibility).
		const unsigned long wParams[] = { W0, W1, W2, W3, W4 };
		const std::string wKeys[] = { ComParamKey(0x30), ComParamKey(0x31),
			ComParamKey(0x32), ComParamKey(0x33), ComParamKey(0x34) };
		for (int i = 0; i < 5 && configCount < 8; ++i)
		{
			config[configCount].Parameter = wParams[i];
			config[configCount].Value = GetParam(params, wKeys[i].c_str(), 300);
			++configCount;
		}
		if (configCount < 8)
		{
			config[configCount].Parameter = FIVE_BAUD_MOD;
			config[configCount].Value = 1;
			++configCount;
		}
	}

	if (configCount == 0)
	{
		return STATUS_NOERROR;
	}

	SCONFIG_LIST configList;
	configList.NumOfParams = static_cast<UNUM32>(configCount);
	configList.ConfigPtr = config;

	long ret = _PassThruIoctl(m_channelID, SET_CONFIG, &configList, nullptr);
	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		_PassThruGetLastError(err);
		LOGGER.logWarn("ComLogicalLink/ApplyJ2534Config", "SET_CONFIG failed %u, %s", ret, err);
		SetLastError(MapJ2534Error(ret));
	}
	else
	{
		LOGGER.logInfo("ComLogicalLink/ApplyJ2534Config", "Applied %d config params (DATA_RATE=%u)", configCount, config[0].Value);
	}

	return ret;
}

T_PDU_ERROR ComLogicalLink::GetStatus(T_PDU_STATUS& status)
{
	status = m_status.load();
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::GetStatus(UNUM32 hCoP, T_PDU_STATUS& status)
{
	std::shared_ptr<ComPrimitive> cop;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		for (const auto& entry : m_copQueue)
		{
			if (entry->getHandle() == hCoP)
			{
				cop = entry;
				break;
			}
		}
	}

	if (cop == nullptr || cop->getHandle() == 0)
	{
		status = PDU_COPST_FINISHED;
		return PDU_ERR_INVALID_HANDLE;
	}

	status = cop->GetStatus();
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::Cancel(UNUM32 hCoP)
{
	std::shared_ptr<ComPrimitive> cop;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		for (const auto& entry : m_copQueue)
		{
			if (entry->getHandle() == hCoP)
			{
				cop = entry;
				break;
			}
		}
	}

	if (cop == nullptr || cop->getHandle() == 0)
	{
		return PDU_ERR_INVALID_HANDLE;
	}

	PDU_EVENT_ITEM* evt = nullptr;
	cop->Cancel(evt);
	SignalEvent(evt);
	return PDU_STATUS_NOERROR;
}

UNUM32 ComLogicalLink::StartComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag)
{
	if (m_status.load() == PDU_CLLST_OFFLINE || m_channelID == 0)
	{
		LOGGER.logWarn("ComLogicalLink/StartComPrimitive", "CLL is not connected");
		return 0;
	}

	// ISO 22900-2 9.4.17.2: TempParamUpdate attaches the working buffer to the CoP and
	// immediately restores the working buffer to the active buffer.
	if (pCopCtrlData != nullptr && pCopCtrlData->TempParamUpdate == 1)
	{
		CopyActiveToWorking();
	}

	std::shared_ptr<ComPrimitive> cop;

	switch (CoPType)
	{
	case PDU_COPT_DELAY:
	case PDU_COPT_UPDATEPARAM:
	case PDU_COPT_RESTORE_PARAM:
		cop = std::make_shared<DelayComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
		break;
	default:
		switch (m_protocol)
		{
		case CLL_ISO14230:
			cop = std::make_shared<ISO14230ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_ISO9141:
			cop = std::make_shared<ISO9141ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_KW82:
			cop = std::make_shared<KW82ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_CAN:
			cop = std::make_shared<CANComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		case CLL_ISO15765:
			cop = std::make_shared<ISO15765ComPrimitive>(CoPType, CoPDataSize, pCoPData, pCopCtrlData, pCoPTag, m_protocolID);
			break;
		default:
			LOGGER.logError("ComLogicalLink/StartComPrimitive", "Invalid protocol %u", m_protocol);
			return 0;
		}
		break;
	}

	cop->SetRawMode(m_rawMode);
	cop->SetJ2534ProtocolId(m_j2534ProtocolID);

	// ComParam buffer operations are executed when the UPDATEPARAM/RESTORE_PARAM CoP is queued.
	if (CoPType == PDU_COPT_UPDATEPARAM)
	{
		CopyWorkingToActive();
		ApplyJ2534Config();
	}
	else if (CoPType == PDU_COPT_RESTORE_PARAM)
	{
		CopyActiveToWorking();
	}

	{
		std::lock_guard<std::mutex> lock(m_copLock);
		m_copQueue.push_back(cop);
	}

	return cop->getHandle();
}

long ComLogicalLink::StartMsgFilter(unsigned long filterType)
{
	PDU_IO_FILTER_DATA filter = {};
	filter.FilterType = (filterType == PDU_FLT_BLOCK) ? PDU_FLT_BLOCK : PDU_FLT_PASS;
	filter.FilterNumber = 1;
	filter.FilterCompareSize = 4;

	PDU_IO_FILTER_LIST list = {};
	list.NumFilterEntries = 1;
	list.pFilterData = &filter;
	return StartMsgFilters(&list);
}

long ComLogicalLink::StartMsgFilters(const PDU_IO_FILTER_LIST* pFilters)
{
	if (pFilters == nullptr || (pFilters->NumFilterEntries > 0 && pFilters->pFilterData == nullptr))
	{
		return ERR_NULL_PARAMETER;
	}

	if (!m_running.load() || m_channelID == 0)
	{
		// D-PDU host might not call PDUConnect before starting a message filter.
		long ret = Connect();
		if (ret != STATUS_NOERROR)
		{
			return ret;
		}
	}

	for (UNUM32 i = 0; i < pFilters->NumFilterEntries; ++i)
	{
		const PDU_IO_FILTER_DATA& filter = pFilters->pFilterData[i];
		unsigned long j2534FilterType = PASS_FILTER;
		if (filter.FilterType == PDU_FLT_BLOCK || filter.FilterType == PDU_FLT_BLOCK_UUDT)
		{
			j2534FilterType = BLOCK_FILTER;
		}
		else if (filter.FilterType != PDU_FLT_PASS && filter.FilterType != PDU_FLT_PASS_UUDT)
		{
			LOGGER.logWarn("StartMsgFilters", "Unsupported filterType 0x%x, defaulting to PASS_FILTER", filter.FilterType);
		}

		UNUM32 compareSize = std::min<UNUM32>(filter.FilterCompareSize, 12);
		unsigned long filterProtoId = (m_protocol == CLL_ISO15765)
			? ((m_j2534ProtocolID == ISO15765_PS) ? CAN_PS :
				((m_j2534ProtocolID == SW_ISO15765_PS) ? SW_CAN_PS : CAN))
			: m_j2534ProtocolID;
		PASSTHRU_MSG mask = { filterProtoId, 0, 0, 0, compareSize, compareSize, {} };
		PASSTHRU_MSG pattern = { filterProtoId, 0, 0, 0, compareSize, compareSize, {} };
		memcpy(mask.Data, filter.FilterMaskMessage, compareSize);
		memcpy(pattern.Data, filter.FilterPatternMessage, compareSize);

		unsigned long filterId = 0;
		long ret = _PassThruStartMsgFilter(m_channelID, j2534FilterType, &mask, &pattern, nullptr, &filterId);
		if (ret != STATUS_NOERROR)
		{
			char err[256] = { 0 };
			_PassThruGetLastError(err);
			LOGGER.logWarn("StartMsgFilters", "_PassThruStartMsgFilter ret: %d, %s", ret, err);
			SetLastError(MapJ2534Error(ret));
			return ret;
		}

		{
			std::lock_guard<std::mutex> lock(m_eventLock);
			if (filter.FilterNumber >= 1 && filter.FilterNumber <= 64)
			{
				m_filterIds[filter.FilterNumber] = filterId;
			}
		}
		LOGGER.logInfo("StartMsgFilters", "FilterNumber %u -> J2534 filterId %u", filter.FilterNumber, filterId);
	}

	return STATUS_NOERROR;
}

long ComLogicalLink::StopMsgFilter(UNUM32 filterNumber)
{
	unsigned long filterId = 0;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		auto it = m_filterIds.find(filterNumber);
		if (it == m_filterIds.end())
		{
			return ERR_INVALID_FILTER_ID;
		}
		filterId = it->second;
		m_filterIds.erase(it);
	}

	long ret = (m_channelID != 0) ? _PassThruStopMsgFilter(m_channelID, filterId) : STATUS_NOERROR;
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logWarn("StopMsgFilter", "_PassThruStopMsgFilter(%u) failed %u", filterId, ret);
	}
	return ret;
}

long ComLogicalLink::ClearMsgFilters()
{
	std::map<UNUM32, unsigned long> filters;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		filters.swap(m_filterIds);
	}

	long ret = STATUS_NOERROR;
	for (const auto& entry : filters)
	{
		if (m_channelID != 0)
		{
			long single = _PassThruStopMsgFilter(m_channelID, entry.second);
			if (single != STATUS_NOERROR)
			{
				ret = single;
			}
		}
	}
	return ret;
}

long ComLogicalLink::ClearRxBuffer()
{
	if (m_channelID == 0)
	{
		return STATUS_NOERROR;
	}
	return _PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
}

void ComLogicalLink::ClearEventQueue()
{
	std::queue<std::unique_ptr<PDU_EVENT_ITEM>> discarded;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		discarded.swap(m_eventQueue);
	}
	while (!discarded.empty())
	{
		DestroyEventItem(discarded.front().release());
		discarded.pop();
	}
}

void ComLogicalLink::ClearCopQueue()
{
	std::vector<std::shared_ptr<ComPrimitive>> cops;
	{
		std::lock_guard<std::mutex> lock(m_copLock);
		cops.swap(m_copQueue);
	}
	for (const auto& cop : cops)
	{
		PDU_EVENT_ITEM* evt = nullptr;
		cop->Cancel(evt);
		SignalEvent(evt);
		cop->Destroy();
	}
}

void ComLogicalLink::SetTxQueueSuspended(bool suspended)
{
	m_txSuspended.store(suspended);
	{
		std::lock_guard<std::mutex> lock(m_runMutex);
		m_runCv.notify_all();
	}
}

void ComLogicalLink::SetEventQueueProperties(UNUM32 queueSize, UNUM32 queueMode)
{
	std::lock_guard<std::mutex> lock(m_eventLock);
	m_eventQueueLimit = queueSize;
	m_eventQueueMode = queueMode;
}

T_PDU_ERROR ComLogicalLink::LockPduResource(UNUM32 lockMask)
{
	UNUM32 current = m_lockMask.load();
	if ((current & lockMask) != 0)
	{
		return PDU_ERR_RSC_LOCKED;
	}
	m_lockMask.store(current | lockMask);
	return PDU_STATUS_NOERROR;
}

T_PDU_ERROR ComLogicalLink::UnlockPduResource(UNUM32 lockMask)
{
	UNUM32 current = m_lockMask.load();
	if ((current & lockMask) != lockMask)
	{
		return PDU_ERR_RSC_NOT_LOCKED;
	}
	m_lockMask.store(current & ~lockMask);
	return PDU_STATUS_NOERROR;
}

void ComLogicalLink::RegisterEventCallback(CALLBACKFNC cb)
{
	std::lock_guard<std::mutex> lock(m_callbackLock);
	m_eventCallbackFnc = cb;
}

void ComLogicalLink::SignalEvents(CALLBACKFNC cb)
{
	if (cb != nullptr)
	{
		cb(PDU_EVT_DATA_AVAILABLE, m_hMod, m_hCLL, m_pCllTag, GetPduApiTag());
	}
}

void ComLogicalLink::NotifyEventAvailable()
{
	CALLBACKFNC cb = nullptr;
	{
		std::lock_guard<std::mutex> lock(m_callbackLock);
		cb = m_eventCallbackFnc;
	}
	SignalEvents(cb);
}

void ComLogicalLink::QueueEvent(std::unique_ptr<PDU_EVENT_ITEM> pEvt)
{
	if (pEvt == nullptr)
	{
		return;
	}

	auto now = std::chrono::high_resolution_clock::now();
	pEvt->Timestamp = static_cast<UNUM32>(std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count());

	std::unique_ptr<PDU_EVENT_ITEM> dropped;
	bool wasEmpty = false;
	bool dataLost = false;

	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		wasEmpty = m_eventQueue.empty();

		if (m_eventQueueMode == PDU_QUE_LIMITED && m_eventQueueLimit > 0 &&
			m_eventQueue.size() >= m_eventQueueLimit)
		{
			dataLost = true;
		}
		else if (m_eventQueueMode == PDU_QUE_CIRCULAR && m_eventQueueLimit > 0 &&
			m_eventQueue.size() >= m_eventQueueLimit)
		{
			dropped = std::move(m_eventQueue.front());
			m_eventQueue.pop();
			dataLost = true;
		}

		if (!dataLost)
		{
			LOGGER.logInfo("ComLogicalLink/QueueEvent", "Queued event %p", pEvt.get());
			m_eventQueue.push(std::move(pEvt));
		}
	}

	DestroyEventItem(dropped.release());

	if (dataLost)
	{
		CALLBACKFNC cb = nullptr;
		{
			std::lock_guard<std::mutex> lock(m_callbackLock);
			cb = m_eventCallbackFnc;
		}
		if (cb != nullptr)
		{
			cb(PDU_EVT_DATA_LOST, m_hMod, m_hCLL, m_pCllTag, GetPduApiTag());
		}
	}
	else if (wasEmpty)
	{
		// ISO 22900-2 9.4.22 NOTE 1: callback on empty -> non-empty transition only.
		NotifyEventAvailable();
	}
}

void ComLogicalLink::QueueErrorEvent(UNUM32 hCoP, void* pCoPTag, T_PDU_ERR_EVT error)
{
	SetLastError(error);
	auto* evt = new PDU_EVENT_ITEM;
	evt->hCop = hCoP;
	evt->ItemType = PDU_IT_ERROR;
	evt->pCoPTag = pCoPTag;
	auto* data = new PDU_ERROR_DATA;
	data->ErrorCodeId = error;
	data->ExtraErrorInfoId = 0;
	evt->pData = data;
	SignalEvent(evt);
}

void ComLogicalLink::SignalEvent(PDU_EVENT_ITEM* pEvt)
{
	QueueEvent(std::unique_ptr<PDU_EVENT_ITEM>(pEvt));
}

bool ComLogicalLink::GetEvent(PDU_EVENT_ITEM* & pEvt)
{
	std::unique_ptr<PDU_EVENT_ITEM> evt;
	{
		std::lock_guard<std::mutex> lock(m_eventLock);
		if (m_eventQueue.empty())
		{
			return false;
		}
		evt = std::move(m_eventQueue.front());
		m_eventQueue.pop();
	}

	std::shared_ptr<ComPrimitive> finishedCop;
	if (evt->ItemType == PDU_IT_STATUS && evt->pData != nullptr)
	{
		PDU_STATUS_DATA state = *static_cast<PDU_STATUS_DATA*>(evt->pData);
		if (state == PDU_COPST_FINISHED || state == PDU_COPST_CANCELLED)
		{
			std::lock_guard<std::mutex> lock(m_copLock);
			for (auto it = m_copQueue.begin(); it != m_copQueue.end(); ++it)
			{
				if ((*it)->getHandle() == evt->hCop)
				{
					finishedCop = *it;
					m_copQueue.erase(it);
					break;
				}
			}
		}
	}

	// ISO 22900-2 9.4.17.1: destroy the CoP when its final status item is read.
	if (finishedCop != nullptr)
	{
		finishedCop->Destroy();
	}

	pEvt = evt.release();
	return true;
}

bool ComLogicalLink::WaitRunLoop(UNUM32 milliseconds)
{
	std::unique_lock<std::mutex> lock(m_runMutex);
	m_runCv.wait_for(lock, std::chrono::milliseconds(milliseconds), [this]() {
		return !m_running.load() || m_txSuspended.load();
	});
	return m_running.load() && !m_txSuspended.load();
}

void ComLogicalLink::run()
{
	LOGGER.logInfo("ComLogicalLink/run", "ChannelId %u RunLoop started...", m_channelID);

	while (m_running.load())
	{
		if (!WaitRunLoop(10))
		{
			continue;
		}

		std::vector<std::shared_ptr<ComPrimitive>> cops;
		{
			std::lock_guard<std::mutex> lock(m_copLock);
			for (auto it = m_copQueue.begin(); it != m_copQueue.end();)
			{
				if ((*it)->getHandle() == 0 || (*it)->GetStatus() == PDU_COPST_FINISHED ||
					(*it)->GetStatus() == PDU_COPST_CANCELLED)
				{
					it = m_copQueue.erase(it);
				}
				else
				{
					++it;
				}
			}
			cops = m_copQueue;
		}

		for (const auto& cop : cops)
		{
			if (!m_running.load())
			{
				break;
			}
			LOGGER.logInfo("ComLogicalLink/run", "Processing cop %u", cop->getHandle());
			ProcessCop(cop);
		}
	}

	LOGGER.logInfo("ComLogicalLink/run", "ChannelId %u RunLoop stopped", m_channelID);
}

void ComLogicalLink::ProcessCop(std::shared_ptr<ComPrimitive> cop)
{
	long ret = STATUS_NOERROR;
	PDU_EVENT_ITEM* pEvt = nullptr;

	cop->Execute(pEvt);
	SignalEvent(pEvt);
	pEvt = nullptr;

	switch (cop->getType())
	{
	case PDU_COPT_STARTCOMM:
		ret = StartComm(cop);
		break;
	case PDU_COPT_STOPCOMM:
		ret = StopComm(cop);
		break;
	case PDU_COPT_SENDRECV:
		ret = SendRecv(cop);
		break;
	case PDU_COPT_DELAY:
	case PDU_COPT_UPDATEPARAM:
	case PDU_COPT_RESTORE_PARAM:
		break;
	default:
		ret = ERR_FAILED;
		break;
	}

	if (ret != STATUS_NOERROR)
	{
		char err[256] = { 0 };
		if (_PassThruGetLastError != nullptr)
		{
			_PassThruGetLastError(err);
		}
		LOGGER.logError("ComLogicalLink/ProcessCop", "Failed processing cop %u coptype %u, ret %u, %s",
			cop->getHandle(), cop->getType(), ret, err);

		// Report an asynchronous error and finish the CoP instead of retrying indefinitely.
		QueueErrorEvent(cop->getHandle(), cop->GetTag(), MapJ2534Error(ret));
	}

	cop->ForceFinish(pEvt);
	SignalEvent(pEvt);
}

long ComLogicalLink::StartComm(std::shared_ptr<ComPrimitive> cop)
{
	// Not all J2534 drivers implement CLEAR_RX_BUFFER; ignore failure here.
	_PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);

	long ret = STATUS_NOERROR;
	PDU_EVENT_ITEM* pEvt = nullptr;
	ret = cop->StartComm(m_channelID, pEvt);
	if (ret == STATUS_NOERROR)
	{
		QueueEvent(std::unique_ptr<PDU_EVENT_ITEM>(pEvt));

		m_status.store(PDU_CLLST_COMM_STARTED);
		auto* statusEvt = new PDU_EVENT_ITEM;
		statusEvt->hCop = PDU_HANDLE_UNDEF;
		statusEvt->ItemType = PDU_IT_STATUS;
		statusEvt->pCoPTag = nullptr;
		statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
		SignalEvent(statusEvt);
	}
	else
	{
		DestroyEventItem(pEvt);
	}

	return ret;
}

long ComLogicalLink::StopComm(std::shared_ptr<ComPrimitive> cop)
{
	PDU_EVENT_ITEM* pEvt = nullptr;
	long ret = cop->StopComm(m_channelID, pEvt);
	DestroyEventItem(pEvt);

	if (ret == STATUS_NOERROR)
	{
		m_status.store(PDU_CLLST_ONLINE);
		auto* statusEvt = new PDU_EVENT_ITEM;
		statusEvt->hCop = PDU_HANDLE_UNDEF;
		statusEvt->ItemType = PDU_IT_STATUS;
		statusEvt->pCoPTag = nullptr;
		statusEvt->pData = new PDU_STATUS_DATA(m_status.load());
		SignalEvent(statusEvt);

		ret = _PassThruIoctl(m_channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
	}

	return ret;
}

long ComLogicalLink::SendRecv(std::shared_ptr<ComPrimitive> cop)
{
	PDU_EVENT_ITEM* pEvt = nullptr;
	long ret = cop->SendRecv(m_channelID, pEvt);
	if (ret == STATUS_NOERROR)
	{
		SignalEvent(pEvt);
	}
	else
	{
		DestroyEventItem(pEvt);
	}

	return ret;
}
