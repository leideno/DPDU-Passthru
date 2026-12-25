#pragma once

#include "pdu_api.h"
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>

class ComPrimitive
{
public:
	ComPrimitive(UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, unsigned long m_protocolID);
	virtual ~ComPrimitive();

	ComPrimitive(const ComPrimitive&) = delete;
	ComPrimitive& operator=(const ComPrimitive&) = delete;

	UNUM32 getHandle();
	UNUM32 getType();
	void* GetTag() const { return m_pCoPTag; }

	virtual long StartComm(unsigned long channelID, PDU_EVENT_ITEM* & pEvt) = 0;
	virtual long StopComm(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) = 0;
	virtual long SendRecv(unsigned long channelID, PDU_EVENT_ITEM*& pEvt) = 0;

	T_PDU_STATUS GetStatus();
	T_PDU_ERR_EVT GetLastError() const;

	void Execute(PDU_EVENT_ITEM*& pEvt);
	void Finish(PDU_EVENT_ITEM*& pEvt);
	void ForceFinish(PDU_EVENT_ITEM*& pEvt);
	void Cancel(PDU_EVENT_ITEM*& pEvt);
	void Destroy();

	// Periodic TX support
	void StartPeriodicTx(unsigned long channelID);
	void StopPeriodicTx();
	void SetRawMode(bool rawMode) { m_rawMode = rawMode; }
	void SetJ2534ProtocolId(unsigned long id) { m_j2534ProtocolID = id; }

protected:
	void GenerateStatusEvent(PDU_EVENT_ITEM*& pEvt);
	void GenerateResultEvent(PDU_EVENT_ITEM*& pEvt, const UNUM8* pData, UNUM32 dataSize);
	void SetLastError(T_PDU_ERR_EVT error) { m_lastError.store(error); }
	unsigned long ApplyTxFlags() const;
	bool MatchExpectedResponse(const UNUM8* pData, UNUM32 dataSize, UNUM32& acceptanceId) const;

	// Periodic TX thread function
	void PeriodicTxThread(unsigned long channelID);

	std::atomic<T_PDU_STATUS> m_state;

	UNUM32 m_hCoP;
	UNUM32 m_CoPType;
	std::vector<UNUM8> m_CoPData;
	PDU_COP_CTRL_DATA m_CopCtrlData;
	void* m_pCoPTag;

	unsigned long m_protocolID;
	unsigned long m_j2534ProtocolID;
	bool m_rawMode;
	std::atomic<T_PDU_ERR_EVT> m_lastError;

	UNUM8 m_destAddr;

	// Deep-copied copies of caller-owned control data (expected responses, TxFlag bytes)
	std::vector<UNUM8> m_txFlagData;
	struct OwnedExpectedResponse
	{
		UNUM32 AcceptanceId;
		std::vector<UNUM8> Mask;
		std::vector<UNUM8> Pattern;
		std::vector<UNUM32> UniqueRespIds;
	};
	std::vector<OwnedExpectedResponse> m_expectedResponses;

	// Periodic TX
	std::mutex m_periodicMutex;
	std::condition_variable m_periodicCv;
	std::thread m_periodicTxThread;
	std::atomic<bool> m_periodicTxRunning{ false };

	static std::atomic<UNUM32> m_hCoPCtr;
};
