#include "pch.h"
#include "pdu_api.h"
#include "dpdu.h"
#include "ComPrimitive.h"
#include "Logger.h"
#include "Settings.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <string>
#include <sstream>
#include <memory>
#include <chrono>

std::atomic<UNUM32> ComPrimitive::m_hCoPCtr{ 1 };

ComPrimitive::ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData,
                           void* pCoPTag, unsigned long protocolID) :
	m_state(PDU_COPST_IDLE), m_CoPType(CoPType), m_pCoPTag(pCoPTag), m_protocolID(protocolID),
	m_j2534ProtocolID(protocolID), m_rawMode(false), m_lastError(PDU_ERR_EVT_NOERROR), m_destAddr(0)
{
	if (CoPDataSize > 0 && pCoPData != nullptr)
	{
		m_CoPData.assign(pCoPData, pCoPData + CoPDataSize);
	}

	m_CopCtrlData = {};
	if (pCopCtrlData != nullptr)
	{
		m_CopCtrlData = *pCopCtrlData;
		m_CopCtrlData.TxFlag.pFlagData = nullptr;
		m_CopCtrlData.TxFlag.NumFlagBytes = 0;
		m_CopCtrlData.pExpectedResponseArray = nullptr;
		m_CopCtrlData.NumPossibleExpectedResponses = 0;

		// Deep-copy TxFlag bytes so the caller can free them after PDUStartComPrimitive returns.
		if (pCopCtrlData->TxFlag.NumFlagBytes > 0 && pCopCtrlData->TxFlag.pFlagData != nullptr)
		{
			m_txFlagData.assign(pCopCtrlData->TxFlag.pFlagData,
				pCopCtrlData->TxFlag.pFlagData + pCopCtrlData->TxFlag.NumFlagBytes);
			m_CopCtrlData.TxFlag.pFlagData = m_txFlagData.data();
			m_CopCtrlData.TxFlag.NumFlagBytes = static_cast<UNUM32>(m_txFlagData.size());
		}

		// Deep-copy expected response arrays (including mask/pattern/unique IDs).
		for (UNUM32 i = 0; i < pCopCtrlData->NumPossibleExpectedResponses && pCopCtrlData->pExpectedResponseArray != nullptr; ++i)
		{
			const PDU_EXP_RESP_DATA& src = pCopCtrlData->pExpectedResponseArray[i];
			OwnedExpectedResponse dst;
			dst.AcceptanceId = src.AcceptanceId;
			if (src.NumMaskPatternBytes > 0 && src.pMaskData != nullptr && src.pPatternData != nullptr)
			{
				dst.Mask.assign(src.pMaskData, src.pMaskData + src.NumMaskPatternBytes);
				dst.Pattern.assign(src.pPatternData, src.pPatternData + src.NumMaskPatternBytes);
			}
			if (src.NumUniqueRespIds > 0 && src.pUniqueRespIds != nullptr)
			{
				dst.UniqueRespIds.assign(src.pUniqueRespIds, src.pUniqueRespIds + src.NumUniqueRespIds);
			}
			m_expectedResponses.push_back(std::move(dst));
		}
	}

	// Handle 0 is reserved for "destroyed" (PDU_ERR_INVALID_HANDLE).
	UNUM32 id = m_hCoPCtr.fetch_add(1);
	m_hCoP = (id == 0 || id == PDU_ID_UNDEF || id == PDU_HANDLE_UNDEF) ? m_hCoPCtr.fetch_add(1) : id;
}

ComPrimitive::~ComPrimitive()
{
	StopPeriodicTx();
}

UNUM32 ComPrimitive::getHandle()
{
	return m_hCoP;
}

UNUM32 ComPrimitive::getType()
{
	return m_CoPType;
}

void ComPrimitive::Execute(PDU_EVENT_ITEM*& pEvt)
{
	if (m_state.load() != PDU_COPST_EXECUTING)
	{
		m_state.store(PDU_COPST_EXECUTING);
		GenerateStatusEvent(pEvt);
	}
}

T_PDU_STATUS ComPrimitive::GetStatus()
{
	return m_state.load();
}

void ComPrimitive::Cancel(PDU_EVENT_ITEM*& pEvt)
{
	StopPeriodicTx();
	T_PDU_STATUS expected = m_state.load();
	if (expected != PDU_COPST_CANCELLED && expected != PDU_COPST_FINISHED)
	{
		m_state.store(PDU_COPST_CANCELLED);
		GenerateStatusEvent(pEvt);
	}
}

void ComPrimitive::Destroy()
{
	LOGGER.logInfo("ComPrimitive/Destroy", "hCoP %u", m_hCoP);
	StopPeriodicTx();
	m_hCoP = 0;
}

void ComPrimitive::Finish(PDU_EVENT_ITEM*& pEvt)
{
	if (m_CopCtrlData.NumSendCycles == 0 && m_CopCtrlData.NumReceiveCycles == 0)
	{
		T_PDU_STATUS expected = m_state.load();
		if (expected != PDU_COPST_FINISHED && expected != PDU_COPST_CANCELLED)
		{
			m_state.store(PDU_COPST_FINISHED);
			GenerateStatusEvent(pEvt);
		}
	}
}

void ComPrimitive::ForceFinish(PDU_EVENT_ITEM*& pEvt)
{
	StopPeriodicTx();
	m_CopCtrlData.NumSendCycles = 0;
	m_CopCtrlData.NumReceiveCycles = 0;
	T_PDU_STATUS current = m_state.load();
	if (current != PDU_COPST_FINISHED && current != PDU_COPST_CANCELLED)
	{
		m_state.store(PDU_COPST_FINISHED);
		GenerateStatusEvent(pEvt);
	}
}

void ComPrimitive::GenerateStatusEvent(PDU_EVENT_ITEM*& pEvt)
{
	auto evt = std::make_unique<PDU_EVENT_ITEM>();
	evt->hCop = m_hCoP;
	evt->ItemType = PDU_IT_STATUS;
	evt->pCoPTag = m_pCoPTag;
	evt->pData = new PDU_STATUS_DATA(m_state.load());
	pEvt = evt.release();
}

void ComPrimitive::GenerateResultEvent(PDU_EVENT_ITEM*& pEvt, const UNUM8* pData, UNUM32 dataSize)
{
	UNUM32 acceptanceId = 1;
	if (!MatchExpectedResponse(pData, dataSize, acceptanceId))
	{
		LOGGER.logInfo("ComPrimitive/Result", "Response did not match any expected response, using default AcceptanceId=1");
		acceptanceId = 1;
	}

	auto evt = std::make_unique<PDU_EVENT_ITEM>();
	evt->hCop = m_hCoP;
	evt->ItemType = PDU_IT_RESULT;
	evt->pCoPTag = m_pCoPTag;
	evt->pData = new PDU_RESULT_DATA;

	auto* pRes = static_cast<PDU_RESULT_DATA*>(evt->pData);
	pRes->AcceptanceId = acceptanceId;
	pRes->NumDataBytes = dataSize;
	pRes->pDataBytes = new UNUM8[dataSize];
	pRes->pExtraInfo = nullptr;
	pRes->RxFlag.NumFlagBytes = 0;
	pRes->RxFlag.pFlagData = nullptr;
	pRes->StartMsgTimestamp = 0;
	pRes->TimestampFlags.NumFlagBytes = 0;
	pRes->TimestampFlags.pFlagData = nullptr;
	pRes->TxMsgDoneTimestamp = 0;
	pRes->UniqueRespIdentifier = PDU_ID_UNDEF;

	if (dataSize > 0 && pData != nullptr)
	{
		memcpy(pRes->pDataBytes, pData, dataSize);
	}

	pEvt = evt.release();
}

unsigned long ComPrimitive::ApplyTxFlags() const
{
	unsigned long txFlags = 0;

	// ISO 22900-2 Table D.4 (TxFlag). Most bits only apply in RawMode.
	if (m_CopCtrlData.TxFlag.NumFlagBytes >= 4 && m_CopCtrlData.TxFlag.pFlagData != nullptr)
	{
		const UNUM8* f = m_CopCtrlData.TxFlag.pFlagData;

		// Byte 2, bit 1: WAIT_P3_MIN_ONLY (ISO 14230)
		if ((f[2] & 0x02) && (m_protocolID == ISO9141 || m_protocolID == ISO14230))
		{
			txFlags |= WAIT_P3_MIN_ONLY;
		}

		// Byte 2, bit 0: CAN_29BIT_ID (RAW_MODE only)
		if ((f[2] & 0x01) && (m_protocolID == CAN || m_protocolID == ISO15765))
		{
			txFlags |= CAN_29BIT_ID;
		}

		// Byte 3, bit 7: ISO15765_ADDR_TYPE (RAW_MODE only)
		if ((f[3] & 0x80) && m_protocolID == ISO15765)
		{
			txFlags |= ISO15765_ADDR_TYPE;
		}

		// Byte 3, bit 6: ISO15765_FRAME_PAD (RAW_MODE only)
		if ((f[3] & 0x40) && m_protocolID == ISO15765)
		{
			txFlags |= ISO15765_FRAME_PAD;
		}
	}

	if (m_rawMode && (m_protocolID == CAN || m_protocolID == ISO15765) && m_CoPData.size() >= 4)
	{
		// RawMode payload starts with 4-byte CAN ID; detect 29-bit IDs (IDE bit in byte 1).
		if (m_CoPData[1] & 0x80)
		{
			txFlags |= CAN_29BIT_ID;
		}
	}

	return txFlags;
}

bool ComPrimitive::MatchExpectedResponse(const UNUM8* pData, UNUM32 dataSize, UNUM32& acceptanceId) const
{
	if (m_expectedResponses.empty() || pData == nullptr)
	{
		return true; // No expected responses configured, accept any response
	}

	for (const auto& expected : m_expectedResponses)
	{
		if (expected.Mask.size() > dataSize)
		{
			continue; // Response too short for this expected response
		}

		bool match = true;
		for (size_t j = 0; j < expected.Mask.size(); ++j)
		{
			if ((pData[j] & expected.Mask[j]) != (expected.Pattern[j] & expected.Mask[j]))
			{
				match = false;
				break;
			}
		}

		if (match && !expected.UniqueRespIds.empty())
		{
			// UniqueRespIdentifier is not populated by the J2534 shim yet; accept the entry.
			LOGGER.logInfo("ComPrimitive/MatchExpectedResponse", "UniqueRespIds configured but not evaluated");
		}

		if (match)
		{
			acceptanceId = expected.AcceptanceId;
			return true;
		}
	}

	return false; // No match found
}

void ComPrimitive::StartPeriodicTx(unsigned long channelID)
{
	if (m_CopCtrlData.NumSendCycles != -1 || m_periodicTxRunning.exchange(true))
	{
		return;
	}

	if (m_CopCtrlData.Time == 0)
	{
		m_periodicTxRunning.store(false);
		LOGGER.logWarn("ComPrimitive/StartPeriodicTx", "Periodic TX requested but Time interval is 0");
		return;
	}

	m_periodicTxThread = std::thread(&ComPrimitive::PeriodicTxThread, this, channelID);
	LOGGER.logInfo("ComPrimitive/StartPeriodicTx", "Started periodic TX for hCoP %u, interval %u ms", m_hCoP, m_CopCtrlData.Time);
}

void ComPrimitive::StopPeriodicTx()
{
	if (!m_periodicTxRunning.exchange(false))
	{
		return;
	}

	{
		std::lock_guard<std::mutex> lock(m_periodicMutex);
		m_periodicCv.notify_all();
	}

	if (m_periodicTxThread.joinable())
	{
		m_periodicTxThread.join();
	}

	LOGGER.logInfo("ComPrimitive/StopPeriodicTx", "Stopped periodic TX for hCoP %u", m_hCoP);
}

void ComPrimitive::PeriodicTxThread(unsigned long channelID)
{
	while (m_periodicTxRunning.load())
	{
		PDU_EVENT_ITEM* pEvt = nullptr;
		long ret = SendRecv(channelID, pEvt);

		if (ret != STATUS_NOERROR)
		{
			LOGGER.logError("ComPrimitive/PeriodicTxThread", "SendRecv failed with %ld", ret);
		}

		// Periodic TX does not forward result events through the D-PDU API event queue.
		if (pEvt != nullptr)
		{
			PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
		}

		std::unique_lock<std::mutex> lock(m_periodicMutex);
		m_periodicCv.wait_for(lock, std::chrono::milliseconds(m_CopCtrlData.Time),
			[this]() { return !m_periodicTxRunning.load(); });
	}
}
