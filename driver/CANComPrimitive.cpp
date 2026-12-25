#include "pch.h"
#include "pdu_api.h"
#include "CANComPrimitive.h"
#include "Logger.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <sstream>
#include <memory>

constexpr int POLL_TIMEOUT_MS = 10;
constexpr int TIMEOUT_MS = 1000;

long CANComPrimitive::StartComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;

	if (m_CoPData.empty())
	{
		LOGGER.logWarn("ComPrimitive/StartComm", "CAN start request has no payload");
		return ERR_INVALID_MSG;
	}

	if (m_CoPData.size() > sizeof(PASSTHRU_MSG::Data))
	{
		LOGGER.logWarn("ComPrimitive/StartComm", "CAN start request too large (%u bytes)", m_CoPData.size());
		return ERR_INVALID_MSG;
	}

	LOGGER.logTraffic("TX", m_CoPData.data(), m_CoPData.size());

	unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
	unsigned long txFlags = ApplyTxFlags();
	PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };
	memcpy(txMsg.Data, m_CoPData.data(), dataSize);

	unsigned long numMsgs = 1;
	ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
	if (ret == STATUS_NOERROR)
	{
		if (m_CopCtrlData.NumSendCycles != -1)
		{
			--m_CopCtrlData.NumSendCycles;
		}
		if (m_CopCtrlData.NumReceiveCycles != -1)
		{
			--m_CopCtrlData.NumReceiveCycles;
		}
		
		// Start periodic TX if NumSendCycles == -1 (infinite)
		if (m_CopCtrlData.NumSendCycles == -1)
		{
			StartPeriodicTx(channelID);
		}
	}
	else
	{
		LOGGER.logError("ComPrimitive/StartComm", "_PassThruWriteMsgs failed %u", ret);
		return ret;
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		PASSTHRU_MSG rxMsg = { 0 };
		numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, POLL_TIMEOUT_MS);
			if (ret == STATUS_NOERROR)
			{
				if (m_CopCtrlData.NumReceiveCycles != -1)
				{
					--m_CopCtrlData.NumReceiveCycles;
				}

				LOGGER.logTraffic("RX", rxMsg.Data, rxMsg.DataSize);
				std::stringstream ss;
				ss << "RX: ";
				for (unsigned int i = 0; i < rxMsg.DataSize; ++i)
				{
					ss << std::hex << (int)rxMsg.Data[i] << " ";
				}
				LOGGER.logInfo("ComPrimitive/StartComm", ss.str().c_str());

				GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/StartComm", "No CAN response available yet");
			ret = STATUS_NOERROR;
		}
	}

	return ret;
}

long CANComPrimitive::StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;
	StopPeriodicTx();
	ret = _PassThruIoctl(channelID, CLEAR_RX_BUFFER, nullptr, nullptr);
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logWarn("ComPrimitive/StopComm", "CLEAR_RX_BUFFER failed %u", ret);
	}
	return ret;
}

long CANComPrimitive::SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;

	if (m_CopCtrlData.NumSendCycles > 0 || m_CopCtrlData.NumSendCycles == -1)
	{
		if (m_CoPData.size() > sizeof(PASSTHRU_MSG::Data))
		{
			LOGGER.logWarn("ComPrimitive/SendRecv", "CAN request too large (%u bytes)", m_CoPData.size());
			return ERR_INVALID_MSG;
		}

		LOGGER.logTraffic("TX", m_CoPData.data(), m_CoPData.size());
		std::stringstream ss;
		ss << "TX: ";
		for (unsigned int i = 0; i < m_CoPData.size(); ++i)
		{
			ss << std::hex << (int)m_CoPData[i] << " ";
		}
		LOGGER.logInfo("ComPrimitive/SendRecv", ss.str().c_str());

		unsigned long dataSize = static_cast<unsigned long>(m_CoPData.size());
		unsigned long txFlags = ApplyTxFlags();
		PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };
		memcpy(txMsg.Data, m_CoPData.data(), dataSize);

		unsigned long numMsgs = 1;
		ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
		if (ret == STATUS_NOERROR)
		{
			if (m_CopCtrlData.NumSendCycles != -1)
			{
				--m_CopCtrlData.NumSendCycles;
			}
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
			if (ret == STATUS_NOERROR)
			{
				LOGGER.logTraffic("RX", rxMsg.Data, rxMsg.DataSize);
				std::stringstream ss;
				ss << "RX: ";
				for (unsigned int i = 0; i < rxMsg.DataSize; ++i)
				{
					ss << std::hex << (int)rxMsg.Data[i] << " ";
				}
				LOGGER.logInfo("ComPrimitive/SendRecv", ss.str().c_str());

				if (m_CopCtrlData.NumReceiveCycles != -1)
				{
					--m_CopCtrlData.NumReceiveCycles;
				}

				GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/SendRecv", "No CAN response received yet");
			ret = STATUS_NOERROR;
		}
	}

	return ret;
}
