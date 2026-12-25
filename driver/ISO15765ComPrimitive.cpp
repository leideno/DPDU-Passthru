#include "pch.h"
#include "pdu_api.h"
#include "ISO15765ComPrimitive.h"
#include "Logger.h"
#include "j2534/j2534_v0404.h"
#include "j2534/shim_loader.h"

#include <sstream>
#include <vector>
#include <algorithm>
#include <memory>

constexpr int POLL_TIMEOUT_MS = 10;
constexpr int TIMEOUT_MS = 1000;

namespace
{
	std::vector<UNUM8> BuildFirstFrame(const std::vector<UNUM8>& copData, bool rawMode, unsigned long txFlags)
	{
		std::vector<UNUM8> result;
		size_t offset = 0;

		// RawMode (CllCreateFlag byte 0 bit 7): pCoPData starts with the 4-byte CAN ID
		// and optionally an extended address byte; leave that prefix untouched.
		if (rawMode && copData.size() >= 4)
		{
			size_t prefixLen = 4;
			if ((txFlags & ISO15765_ADDR_TYPE) && copData.size() >= 5)
			{
				prefixLen = 5;
			}
			result.assign(copData.begin(), copData.begin() + prefixLen);
			offset = prefixLen;
		}

		std::vector<UNUM8> payload(copData.begin() + offset, copData.end());
		if (payload.empty())
		{
			return {};
		}

		std::vector<UNUM8> frame;
		if (payload.size() <= 7)
		{
			// Single frame: PCI byte carries the payload length
			frame.reserve(payload.size() + 1);
			frame.push_back(static_cast<UNUM8>(payload.size()));
			frame.insert(frame.end(), payload.begin(), payload.end());
		}
		else
		{
			// First Frame only - J2534 device handles FC and Consecutive Frames
			frame.reserve(8);
			frame.push_back(0x10); // PCI: First Frame
			frame.push_back(static_cast<UNUM8>((payload.size() >> 8) & 0xFF));
			frame.push_back(static_cast<UNUM8>(payload.size() & 0xFF));
			for (size_t i = 0; i < 6 && i < payload.size(); ++i)
			{
				frame.push_back(payload[i]);
			}
			// Pad to 8 bytes if needed
			while (frame.size() < 8)
			{
				frame.push_back(0x00);
			}
		}

		result.insert(result.end(), frame.begin(), frame.end());
		return result;
	}

	void LogFrame(const char* direction, const std::vector<UNUM8>& frame)
	{
		if (frame.empty())
		{
			return;
		}

		LOGGER.logTraffic(direction, frame.data(), frame.size());
		std::stringstream ss;
		ss << direction << ": ";
		for (UNUM8 byte : frame)
		{
			ss << std::hex << (int)byte << " ";
		}
		LOGGER.logInfo("ComPrimitive/ISO15765", ss.str().c_str());
	}
}

long ISO15765ComPrimitive::StartComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;
	const auto firstFrame = BuildFirstFrame(m_CoPData, m_rawMode, ApplyTxFlags());
	if (firstFrame.empty())
	{
		LOGGER.logWarn("ComPrimitive/StartComm", "ISO15765 start request has no payload");
		return ERR_INVALID_MSG;
	}

	unsigned long numMsgs = 1;
	unsigned long dataSize = static_cast<unsigned long>(firstFrame.size());
	unsigned long txFlags = ApplyTxFlags();
	PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };
	memcpy(txMsg.Data, firstFrame.data(), dataSize);
	LogFrame("TX", firstFrame);

	ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
	if (ret != STATUS_NOERROR)
	{
		LOGGER.logError("ComPrimitive/StartComm", "_PassThruWriteMsgs failed %u", ret);
		return ret;
	}

	if (m_CopCtrlData.NumSendCycles != -1)
	{
		--m_CopCtrlData.NumSendCycles;
	}

	// Start periodic TX if NumSendCycles == -1 (infinite)
	if (m_CopCtrlData.NumSendCycles == -1)
	{
		StartPeriodicTx(channelID);
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		// With FLOW_CONTROL_FILTER, J2534 device reassembles multi-frame response
		// Read the complete reassembled message
		PASSTHRU_MSG rxMsg = { 0 };
		numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, TIMEOUT_MS);
			if (ret == STATUS_NOERROR)
			{
				if (m_CopCtrlData.NumReceiveCycles != -1)
				{
					--m_CopCtrlData.NumReceiveCycles;
				}

				std::vector<UNUM8> response(rxMsg.Data, rxMsg.Data + rxMsg.DataSize);
				LogFrame("RX", response);

				GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/StartComm", "No ISO15765 response received yet");
			ret = STATUS_NOERROR;
		}
		else
		{
			LOGGER.logError("ComPrimitive/StartComm", "_PassThruReadMsgs failed %u", ret);
		}
	}

	return ret;
}

long ISO15765ComPrimitive::StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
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

long ISO15765ComPrimitive::SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt)
{
	long ret = STATUS_NOERROR;

	if (m_CopCtrlData.NumSendCycles > 0 || m_CopCtrlData.NumSendCycles == -1)
	{
		const auto firstFrame = BuildFirstFrame(m_CoPData, m_rawMode, ApplyTxFlags());
		if (!firstFrame.empty())
		{
			unsigned long numMsgs = 1;
			unsigned long dataSize = static_cast<unsigned long>(firstFrame.size());
			unsigned long txFlags = ApplyTxFlags();
			PASSTHRU_MSG txMsg = { m_j2534ProtocolID, 0, txFlags, 0, dataSize, dataSize };
			memcpy(txMsg.Data, firstFrame.data(), dataSize);
			LogFrame("TX", firstFrame);
			ret = _PassThruWriteMsgs(channelID, &txMsg, &numMsgs, TIMEOUT_MS);
			if (ret != STATUS_NOERROR)
			{
				LOGGER.logError("ComPrimitive/SendRecv", "_PassThruWriteMsgs failed %u", ret);
				return ret;
			}
		}
		if (m_CopCtrlData.NumSendCycles != -1)
		{
			--m_CopCtrlData.NumSendCycles;
		}
	}

	if (m_CopCtrlData.NumReceiveCycles > 0 || m_CopCtrlData.NumReceiveCycles == -1)
	{
		// With FLOW_CONTROL_FILTER, J2534 device reassembles multi-frame response
		PASSTHRU_MSG rxMsg = { 0 };
		unsigned long numMsgs = 1;
		ret = _PassThruReadMsgs(channelID, &rxMsg, &numMsgs, TIMEOUT_MS);
			if (ret == STATUS_NOERROR)
			{
				std::vector<UNUM8> response(rxMsg.Data, rxMsg.Data + rxMsg.DataSize);
				LogFrame("RX", response);
				if (m_CopCtrlData.NumReceiveCycles != -1)
				{
					--m_CopCtrlData.NumReceiveCycles;
				}

				GenerateResultEvent(pEvt, rxMsg.Data, rxMsg.DataSize);
			}
		else if (ret == ERR_TIMEOUT || ret == ERR_BUFFER_EMPTY)
		{
			LOGGER.logInfo("ComPrimitive/SendRecv", "No ISO15765 response received yet");
			ret = STATUS_NOERROR;
		}
		else
		{
			LOGGER.logError("ComPrimitive/SendRecv", "_PassThruReadMsgs failed %u", ret);
		}
	}

	return ret;
}
