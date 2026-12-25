#include "pch.h"
#include "pdu_api.h"
#include "dpdu.h"
#include "ISO14230ComPrimitive.h"
#include "Logger.h"
#include "Settings.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <string>
#include <sstream>
#include <memory>

constexpr int POLL_TIMEOUT_MS = 10;
constexpr int TIMEOUT_MS = 1000;

const std::vector<UNUM8> MSG_TESTER_PRESENT_41 = { 0x80, 0x41, 0xf1, 0x01, 0x3e, 0xf1 };

long ISO14230ComPrimitive::StartComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;

	if (m_CopCtrlData.NumReceiveCycles == 0 || m_CopCtrlData.NumSendCycles == 0)
	{
		LOGGER.logInfo("ComPrimitive/StartComm", "finished NumReceiveCycles %u, NumSendCycles %u",
			m_CopCtrlData.NumReceiveCycles, m_CopCtrlData.NumSendCycles);
		return ret;
	}

	LOGGER.logTraffic("TX", m_CoPData.data(), m_CoPData.size());
	std::stringstream ss;
	ss << "TX: ";
	for (unsigned int i = 0; i < m_CoPData.size(); ++i)
	{
		ss << std::hex << (int)m_CoPData[i] << " ";
	}
	LOGGER.logInfo("ComPrimitive/StartComm", ss.str().c_str());

	if (m_CoPData.size() < 2)
	{
		LOGGER.logWarn("ComPrimitive/StartComm", "ISO14230 start request is too short (%u bytes)", m_CoPData.size());
		return ERR_INVALID_MSG;
	}

	unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
	unsigned long txFlags = ApplyTxFlags();
	PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };
	PASSTHRU_MSG rxMsg = { 0 };

	memcpy(txMsg.Data, m_CoPData.data(), dataSize);

	ret = _PassThruIoctl(channelID, FAST_INIT, &txMsg, &rxMsg);
	if (ret == STATUS_NOERROR)
	{
		--m_CopCtrlData.NumSendCycles;
		--m_CopCtrlData.NumReceiveCycles;

		// Start periodic TX if NumSendCycles == -1 (infinite)
		if (m_CopCtrlData.NumSendCycles == -1)
		{
			StartPeriodicTx(channelID);
		}

		m_destAddr = m_CoPData[1];

			LOGGER.logTraffic("RX", rxMsg.Data, rxMsg.DataSize);
			std::stringstream ss;
			ss << "RX: ";
			for (unsigned int i = 0; i < rxMsg.DataSize; ++i)
			{
				ss << std::hex << (int)rxMsg.Data[i] << " ";
			}
			LOGGER.logInfo("ComPrimitive/StartComm", ss.str().c_str());

			GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			LOGGER.logInfo("ComPrimitive/StartComm", "ISO14230 diagnostic session established to 0x%x", m_destAddr);
		}

	return ret;
}

long ISO14230ComPrimitive::StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;
	StopPeriodicTx();
	return ret;
}

static void checksum(std::vector<UNUM8>& data, UNUM32 dataSize)
{
	if (dataSize >= data.size())
	{
		return;
	}

	UNUM8 csum = 0;
	for (UNUM32 i = 0; i < dataSize; ++i)
	{
		csum += data[i];
	}

	data[dataSize] = csum;
}

long ISO14230ComPrimitive::SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;

	if (m_CopCtrlData.NumSendCycles > 0)
	{
		if (TesterPresentWorkaround(pEvt))
		{
			--m_CopCtrlData.NumSendCycles;
			if (m_CopCtrlData.NumReceiveCycles != -1)
			{
				--m_CopCtrlData.NumReceiveCycles;
			}

			return ret;
		}

		if (CheckDestinationAddress(channelID) != STATUS_NOERROR)
		{
			return ret;
		}

		LOGGER.logTraffic("TX", m_CoPData.data(), m_CoPData.size());
		std::stringstream ss;
		ss << "TX: ";
		for (unsigned int i = 0; i < m_CoPData.size(); ++i)
		{
			ss << std::hex << (int)m_CoPData[i] << " ";
		}
		LOGGER.logInfo("ComPrimitive/SendRecv", ss.str().c_str());

		unsigned long numMsgs = 1;

		if (m_CoPData.empty())
		{
			LOGGER.logWarn("ComPrimitive/SendRecv", "ISO14230 request has no payload");
			return ERR_INVALID_MSG;
		}

		unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
		unsigned long txFlags = ApplyTxFlags();
		PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };

		memcpy(txMsg.Data, m_CoPData.data(), dataSize);

		ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);

		if (ret == STATUS_NOERROR)
		{
			--m_CopCtrlData.NumSendCycles;
		}
		else
		{
			LOGGER.logError("ComPrimitive/SendRecv", "_PassThruWriteMsgs failed %u", ret);
		}
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		PASSTHRU_MSG rxMsg = { 0 };
		unsigned long numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, POLL_TIMEOUT_MS);
		if (ret == STATUS_NOERROR && rxMsg.RxStatus == START_OF_MESSAGE)
		{
			memset(&rxMsg, 0, sizeof(rxMsg));
			numMsgs = 1;
			ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, TIMEOUT_MS);
			if (ret == STATUS_NOERROR)
			{
				LOGGER.logTraffic("RX", rxMsg.Data, rxMsg.DataSize);
				std::stringstream ss;
				ss << "RX: ";
				for (unsigned int i = 0; i < rxMsg.DataSize; ++i)
				{
					ss << std::hex << (int)rxMsg.Data[i] << " ";
				}
				ss << "RXStatus: " << std::hex << (int)rxMsg.RxStatus;

				LOGGER.logInfo("ComPrimitive/SendRecv", ss.str().c_str());

				if (m_CopCtrlData.NumReceiveCycles != -1)
				{
					--m_CopCtrlData.NumReceiveCycles;
				}

				GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			}
			else
			{
				LOGGER.logError("ComPrimitive/SendRecv", "_PassThruReadMsgs failed %u", ret);
			}
		}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/SendRecv", "Timeout while waiting SOM");
			ret = STATUS_NOERROR;
		}
	}

	return ret;
}

long ISO14230ComPrimitive::CheckDestinationAddress(unsigned long channelID)
{
	long ret = STATUS_NOERROR;

	if (Settings::AutoRestartComm && m_CoPData.size() >= 2)
	{
		UNUM8 format = m_CoPData[0];

		// Ignore if not physical (10xxxxxx) or functional (11xxxxxx) addressing
		if ((format & 0xC0) != 0x80 && (format & 0xC0) != 0xC0)
		{
			LOGGER.logInfo("ComPrimitive/CheckDestinationAddress", "Ignoring AutoRestartComm");
			return ret; 
		}

		if (m_CoPData[1] != m_destAddr)
		{
			LOGGER.logInfo("ComPrimitive/CheckDestinationAddress", "Destination address mismatch, session 0x%x, msg 0x%x", m_destAddr, m_CoPData[1]);
			LOGGER.logInfo("ComPrimitive/CheckDestinationAddress", "Restarting comm to destination 0x%x", m_CoPData[1]);

std::vector<UNUM8> data = { 0x81, 0x00, 0xf1, 0x81, 0x00 };
		data[1] = m_CoPData[1];
		checksum(data, static_cast<UNUM32>(data.size() - 1));

		PDU_COP_CTRL_DATA ctrlData = {};
		ctrlData.NumReceiveCycles = 1;
		ctrlData.NumSendCycles = 1;

		auto cop = std::make_shared<ISO14230ComPrimitive>(PDU_COPT_STARTCOMM, static_cast<UNUM32>(data.size()), data.data(), &ctrlData, nullptr, m_protocolID);
		cop->SetRawMode(m_rawMode);
		cop->SetJ2534ProtocolId(m_j2534ProtocolID);

		PDU_EVENT_ITEM* pEvt = nullptr;
		ret = cop->StartComm(channelID, pEvt);
		if (ret == STATUS_NOERROR)
		{
			PDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
		}
		}
	}

	return ret;
}

bool ISO14230ComPrimitive::TesterPresentWorkaround(PDU_EVENT_ITEM*& pEvt)
{
	bool ret = false;

	if (Settings::DisableTesterpresent)
	{
		if (m_CoPData == MSG_TESTER_PRESENT_41)
		{
			auto evt = std::make_unique<PDU_EVENT_ITEM>();
			evt->hCop = m_hCoP;
			evt->ItemType = PDU_IT_RESULT;
			evt->pCoPTag = m_pCoPTag;
			evt->pData = new PDU_RESULT_DATA;

			PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)(evt->pData);
			pRes->AcceptanceId = 1;
			pRes->NumDataBytes = 5;
			pRes->pDataBytes = new UNUM8[5]{ 0x81, 0xf1, 0x41, 0x7e, 0x31 };
			pRes->pExtraInfo = nullptr;
			pRes->RxFlag.NumFlagBytes = 0;
			pRes->RxFlag.pFlagData = nullptr;
			pRes->StartMsgTimestamp = 0;
			pRes->TimestampFlags.NumFlagBytes = 0;
			pRes->TimestampFlags.pFlagData = nullptr;
			pRes->TxMsgDoneTimestamp = 0;
			pRes->UniqueRespIdentifier = PDU_ID_UNDEF;

			LOGGER.logInfo("ComPrimitive/TesterPresentWorkaround", "Simulating TesterPresent for DPDU host, message not sent to ECU");

			pEvt = evt.release();
			ret = true;
		}
	}
	else if (Settings::FixTesterpresentDestination)
	{
		if (m_CoPData == MSG_TESTER_PRESENT_41 && m_destAddr != 0)
		{
			m_CoPData[1] = m_destAddr;
			checksum(m_CoPData, static_cast<UNUM32>(m_CoPData.size() - 1));

			LOGGER.logInfo("ComPrimitive/TesterPresentWorkaround", "TesterPresent destination fixed to 0x%x", m_destAddr);

			ret = false;
		}
	}

	return ret;
}