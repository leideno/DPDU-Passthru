#include "pch.h"
#include "MockJ2534.h"
#include "ComPrimitive.h"
#include "ISO15765ComPrimitive.h"
#include "ISO14230ComPrimitive.h"
#include "CANComPrimitive.h"
#include "KW82ComPrimitive.h"
#include "ComLogicalLink.h"
#include "Logger.h"
#include "pdu_api.h"
#include "dpdu.h"

#include <vector>
#include <memory>
#include <cassert>
#include <iostream>

// Test framework macros
#define TEST_ASSERT(cond, msg) \
    do { \
        if (!(cond)) { \
            std::cerr << "FAIL: " << msg << " at " << __FILE__ << ":" << __LINE__ << std::endl; \
            g_testFailed = true; \
        } else { \
            std::cout << "PASS: " << msg << std::endl; \
        } \
        std::cout.flush(); \
        std::cerr.flush(); \
    } while(0)

#define TEST_ASSERT_EQ(a, b, msg) TEST_ASSERT((a) == (b), msg " (expected " #b ", got " #a ")")

// Global test state
static unsigned long g_testChannelID = 0;
static PDU_EVENT_ITEM* g_lastEvent = nullptr;
static bool g_testFailed = false;

// Mock callback for event signaling - matches CALLBACKFNC signature
void __stdcall TestEventCallback(T_PDU_EVT_DATA eventType, UNUM32 hMod, UNUM32 hCLL, void* pCllTag, void* pAPITag)
{
    // Event signaled
}

// Mock PDUDestroyItem for testing
T_PDU_ERROR __stdcall TestPDUDestroyItem(PDU_ITEM* pItem)
{
    if (pItem == nullptr)
    {
        return PDU_ERR_INVALID_PARAMETERS;
    }
    
    switch (pItem->ItemType)
    {
        case PDU_IT_STATUS:
        {
            PDU_EVENT_ITEM* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
            delete static_cast<PDU_STATUS_DATA*>(pIt->pData);
            pIt->pData = nullptr;
            delete pIt;
            break;
        }
        case PDU_IT_RESULT:
        {
            PDU_EVENT_ITEM* pIt = reinterpret_cast<PDU_EVENT_ITEM*>(pItem);
            PDU_RESULT_DATA* pData = static_cast<PDU_RESULT_DATA*>(pIt->pData);
            delete[] pData->pDataBytes;
            pData->pDataBytes = nullptr;
            delete pIt->pData;
            pIt->pData = nullptr;
            delete pIt;
            break;
        }
        default:
            break;
    }
    return PDU_STATUS_NOERROR;
}

// Helper to create a test ComLogicalLink with mocked J2534
std::shared_ptr<ComLogicalLink> CreateTestCLL(Protocol proto, unsigned long& outChannelID)
{
    std::cout << "  CreateTestCLL: Setting up mock J2534..." << std::endl;
    // Set up mock J2534
    SetupMockJ2534();
    std::cout << "  CreateTestCLL: Mock J2534 setup done" << std::endl;
    
    // Open device
    unsigned long deviceID = 0;
    std::cout << "  CreateTestCLL: Opening device..." << std::endl;
    MockPassThruOpen(nullptr, &deviceID);
    std::cout << "  CreateTestCLL: Device opened, deviceID=" << deviceID << std::endl;
    
    // Create CLL
    std::cout << "  CreateTestCLL: Creating CLL..." << std::endl;
    auto cll = std::make_shared<ComLogicalLink>(1, 1, deviceID, proto);
    std::cout << "  CreateTestCLL: CLL created" << std::endl;
    
    // Connect
    std::cout << "  CreateTestCLL: Connecting..." << std::endl;
    long ret = cll->Connect();
    std::cout << "  CreateTestCLL: Connected, ret=" << ret << std::endl;
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "CLL Connect");
    
    // Get the channel ID from the mock device (it's the first/only channel)
    if (g_mockDevice && !g_mockDevice->channels.empty())
    {
        outChannelID = g_mockDevice->channels.begin()->first;
        std::cout << "  CreateTestCLL: ChannelID=" << outChannelID << std::endl;
    }
    
    return cll;
}

// Test ISO15765 First Frame building
bool TestISO15765_FirstFrame()
{
    std::cout << "\n=== Test ISO15765 First Frame ===" << std::endl;
    std::cout.flush();
    g_testFailed = false;
    
    try {
        std::shared_ptr<ComLogicalLink> cll;
        unsigned long channelID = 0;
        std::cout << "  Creating CLL..." << std::endl;
        std::cout.flush();
        cll = CreateTestCLL(CLL_ISO15765, channelID);
        std::cout << "  CLL created, channelID=" << channelID << std::endl;
        std::cout.flush();
        
        // Create a mock response
        PASSTHRU_MSG rxMsg = {0};
        rxMsg.ProtocolID = ISO15765;
        rxMsg.DataSize = 3;
        rxMsg.Data[0] = 0x04;
        rxMsg.Data[1] = 0x05;
        rxMsg.Data[2] = 0x06;
        
        std::cout << "  Pushing RX message..." << std::endl;
        std::cout.flush();
        g_mockDevice->PushRxMessage(channelID, rxMsg);
        std::cout << "  RX message pushed" << std::endl;
        std::cout.flush();
        
        PDU_COP_CTRL_DATA ctrlData = {0};
        ctrlData.NumSendCycles = 1;
        ctrlData.NumReceiveCycles = 1;
        
        std::vector<UNUM8> testData = {0x10, 0x00, 0x03, 0x01, 0x02, 0x03, 0x00, 0x00}; // First Frame with 3 bytes
        ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, 8, testData.data(), &ctrlData, nullptr, ISO15765);
        
        std::cout << "  Calling SendRecv..." << std::endl;
        std::cout.flush();
        PDU_EVENT_ITEM* pEvt = nullptr;
        long ret = cop.SendRecv(channelID, pEvt);
        std::cout << "  SendRecv returned: " << ret << std::endl;
        std::cout.flush();
        
        TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv returns success");
        TEST_ASSERT(pEvt != nullptr, "Event generated");
        
        if (pEvt)
        {
            std::cout << "  Destroying event item..." << std::endl;
            std::cout.flush();
            TEST_ASSERT_EQ(pEvt->ItemType, PDU_IT_RESULT, "Event type is RESULT");
            PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
            TEST_ASSERT_EQ(pRes->NumDataBytes, 3, "Response has 3 bytes");
            TEST_ASSERT_EQ(pRes->pDataBytes[0], 0x04, "Response byte 0");
            TEST_ASSERT_EQ(pRes->pDataBytes[1], 0x05, "Response byte 1");
            TEST_ASSERT_EQ(pRes->pDataBytes[2], 0x06, "Response byte 2");
            std::cout << "  Calling TestPDUDestroyItem..." << std::endl;
            std::cout.flush();
            TestPDUDestroyItem((PDU_ITEM*)pEvt);
            std::cout << "  TestPDUDestroyItem returned" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  Test finished, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
        
        // Clean up CLL
        std::cout << "  Disconnecting CLL..." << std::endl;
        std::cout.flush();
        if (cll)
        {
            cll->Disconnect();
            std::cout << "  CLL disconnected" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
    } catch (const std::exception& e) {
        std::cerr << "EXCEPTION in test: " << e.what() << std::endl;
        g_testFailed = true;
    } catch (...) {
        std::cerr << "UNKNOWN EXCEPTION in test" << std::endl;
        g_testFailed = true;
    }
    
    std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
    std::cout.flush();
    bool result = !g_testFailed;
    std::cout << "  Returning: " << result << std::endl;
    std::cout.flush();
    return result;
}

// Test ISO15765 Multi-Frame (simulated via J2534 flow control)
bool TestISO15765_MultiFrame()
{
    std::cout << "\n=== Test ISO15765 Multi-Frame ===" << std::endl;
    std::cout.flush();
    g_testFailed = false;
    
    std::shared_ptr<ComLogicalLink> cll;
    unsigned long channelID = 0;
    
    try {
        std::cout << "  Creating CLL..." << std::endl;
        std::cout.flush();
        cll = CreateTestCLL(CLL_ISO15765, channelID);
        std::cout << "  CLL created, channelID=" << channelID << std::endl;
        std::cout.flush();
        
        // Create a large payload (>7 bytes)
        std::vector<UNUM8> largePayload(20, 0xAA); // 20 bytes
        
        PDU_COP_CTRL_DATA ctrlData = {0};
        ctrlData.NumSendCycles = 1;
        ctrlData.NumReceiveCycles = 1;
        
        ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)largePayload.size(), largePayload.data(), &ctrlData, nullptr, ISO15765);
        
        // Mock multi-frame response (reassembled by J2534)
        PASSTHRU_MSG rxMsg = {0};
        rxMsg.ProtocolID = ISO15765;
        rxMsg.DataSize = 15;
        for (int i = 0; i < 15; ++i)
        {
            rxMsg.Data[i] = 0x10 + i;
        }
        
        std::cout << "  Pushing RX message..." << std::endl;
        std::cout.flush();
        g_mockDevice->PushRxMessage(channelID, rxMsg);
        std::cout << "  RX message pushed" << std::endl;
        std::cout.flush();
        
        PDU_EVENT_ITEM* pEvt = nullptr;
        std::cout << "  Calling SendRecv..." << std::endl;
        std::cout.flush();
        long ret = cop.SendRecv(channelID, pEvt);
        std::cout << "  SendRecv returned: " << ret << std::endl;
        std::cout.flush();
        
        TEST_ASSERT_EQ(ret, STATUS_NOERROR, "Multi-frame SendRecv returns success");
        TEST_ASSERT(pEvt != nullptr, "Event generated");
        
        if (pEvt)
        {
            std::cout << "  Destroying event item..." << std::endl;
            std::cout.flush();
            PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
            TEST_ASSERT_EQ(pRes->NumDataBytes, 15, "Reassembled response has 15 bytes");
            std::cout << "  Calling TestPDUDestroyItem..." << std::endl;
            std::cout.flush();
            TestPDUDestroyItem((PDU_ITEM*)pEvt);
            std::cout << "  TestPDUDestroyItem returned" << std::endl;
            std::cout.flush();
        }
        
        std::cout << "  Test finished, g_testFailed=" << g_testFailed << std::endl;
        std::cout.flush();
    } catch (const std::exception& e) {
        std::cerr << "EXCEPTION in test: " << e.what() << std::endl;
        g_testFailed = true;
    } catch (...) {
        std::cerr << "UNKNOWN EXCEPTION in test" << std::endl;
        g_testFailed = true;
    }
    
    // Clean up CLL
    std::cout << "  Disconnecting CLL..." << std::endl;
    std::cout.flush();
    if (cll)
    {
        cll->Disconnect();
        std::cout << "  CLL disconnected" << std::endl;
        std::cout.flush();
    }
    
    std::cout << "  About to return from test, g_testFailed=" << g_testFailed << std::endl;
    std::cout.flush();
    bool result = !g_testFailed;
    std::cout << "  Returning: " << result << std::endl;
    std::cout.flush();
    return result;
}

// Test ISO14230 Checksum
bool TestISO14230_Checksum()
{
    std::cout << "\n=== Test ISO14230 Checksum ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_ISO14230, channelID);
    
    // Test checksum calculation
    std::vector<UNUM8> data = {0x81, 0x10, 0xF1, 0x81}; // 4 bytes
    UNUM8 csum = 0;
    for (size_t i = 0; i < data.size(); ++i)
    {
        csum += data[i];
    }
    
    TEST_ASSERT_EQ(csum, (UNUM8)(0x81 + 0x10 + 0xF1 + 0x81), "Checksum calculation");
    
    // Test with StartComm
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    std::vector<UNUM8> initData = {0x81, 0x10, 0xF1, 0x81, 0x00}; 
    ISO14230ComPrimitive cop(PDU_COPT_STARTCOMM, 5, initData.data(), &ctrlData, nullptr, ISO14230);
    
    // Mock Fast Init response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = ISO14230;
    rxMsg.DataSize = 4;
    rxMsg.Data[0] = 0x83;
    rxMsg.Data[1] = 0xF1;
    rxMsg.Data[2] = 0x10;
    rxMsg.Data[3] = 0xC1;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    PDU_EVENT_ITEM* pEvt = nullptr;
    long ret = cop.StartComm(channelID, pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "ISO14230 StartComm returns success");
    TEST_ASSERT(pEvt != nullptr, "Event generated");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->NumDataBytes, 4, "Response has 4 bytes");
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test CAN ComPrimitive
bool TestCAN_ComPrimitive()
{
    std::cout << "\n=== Test CAN ComPrimitive ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 8, canData.data(), &ctrlData, nullptr, CAN);
    
    // Mock CAN response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 8;
    rxMsg.Data[0] = 0x10;
    rxMsg.Data[1] = 0x20;
    rxMsg.Data[2] = 0x30;
    rxMsg.Data[3] = 0x40;
    rxMsg.Data[4] = 0x50;
    rxMsg.Data[5] = 0x60;
    rxMsg.Data[6] = 0x70;
    rxMsg.Data[7] = 0x80;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    PDU_EVENT_ITEM* pEvt = nullptr;
    long ret = cop.SendRecv(channelID, pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "CAN SendRecv returns success");
    TEST_ASSERT(pEvt != nullptr, "Event generated");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->NumDataBytes, 8, "CAN response has 8 bytes");
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test Expected Response Matching
bool TestExpectedResponse()
{
    std::cout << "\n=== Test Expected Response Matching ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    // Set up expected response
    UNUM8 maskData[] = {0xFF, 0xFF, 0x00};
    UNUM8 patternData[] = {0x7F, 0x10, 0x00};
    
    PDU_EXP_RESP_DATA expected = {0};
    expected.ResponseType = 0;
    expected.AcceptanceId = 42;
    expected.NumMaskPatternBytes = 3;
    expected.pMaskData = maskData;
    expected.pPatternData = patternData;
    expected.NumUniqueRespIds = 0;
    expected.pUniqueRespIds = nullptr;
    
    ctrlData.NumPossibleExpectedResponses = 1;
    ctrlData.pExpectedResponseArray = &expected;
    
    std::vector<UNUM8> reqData = {0x01, 0x10, 0x03};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 3, reqData.data(), &ctrlData, nullptr, CAN);
    
    // Mock matching response
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 3;
    rxMsg.Data[0] = 0x7F;
    rxMsg.Data[1] = 0x10;
    rxMsg.Data[2] = 0x55;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    PDU_EVENT_ITEM* pEvt = nullptr;
    long ret = cop.SendRecv(channelID, pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with expected response returns success");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->AcceptanceId, 42, "AcceptanceId matches expected response");
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    // Test non-matching response
    rxMsg.Data[0] = 0x7E;
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    pEvt = nullptr;
    ret = cop.SendRecv(channelID, pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with non-matching response returns success");
    
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = (PDU_RESULT_DATA*)pEvt->pData;
        TEST_ASSERT_EQ(pRes->AcceptanceId, 1, "Default AcceptanceId=1 for non-match");
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test TxFlag handling
bool TestTxFlags()
{
    std::cout << "\n=== Test TxFlag Handling ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 1;
    
    // Set TxFlag: RAW_MODE (bit 0) + EXT_ADDR (bit 1)
    UNUM8 txFlagData[4] = {0x03, 0x00, 0x00, 0x00};
    ctrlData.TxFlag.NumFlagBytes = 4;
    ctrlData.TxFlag.pFlagData = txFlagData;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03, 0x04};
    CANComPrimitive cop(PDU_COPT_SENDRECV, 4, canData.data(), &ctrlData, nullptr, CAN);
    
    PASSTHRU_MSG rxMsg = {0};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 4;
    rxMsg.Data[0] = 0x10;
    rxMsg.Data[1] = 0x20;
    rxMsg.Data[2] = 0x30;
    rxMsg.Data[3] = 0x40;
    
    g_mockDevice->PushRxMessage(channelID, rxMsg);
    
    PDU_EVENT_ITEM* pEvt = nullptr;
    long ret = cop.SendRecv(channelID, pEvt);
    
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv with TxFlags returns success");
    
    if (pEvt)
    {
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test ComParam Get/Set
bool TestComParams()
{
    std::cout << "\n=== Test ComParam Get/Set ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_ISO15765, channelID);
    
    // Test GetComParam
    PDU_PARAM_ITEM* pParam = nullptr;
    T_PDU_ERROR ret = cll->GetComParam(0x20, &pParam); // DATA_RATE
    
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "GetComParam returns success");
    TEST_ASSERT(pParam != nullptr, "Param item returned");
    
    if (pParam)
    {
        TEST_ASSERT_EQ(pParam->ComParamId, 0x20, "ParamId matches");
        TEST_ASSERT_EQ(pParam->ComParamDataType, PDU_PT_UNUM32, "DataType is UNUM32");
        UNUM32 value = *(UNUM32*)pParam->pComParamData;
        TEST_ASSERT_EQ(value, 500000, "Default baud rate is 500000");
        TestPDUDestroyItem((PDU_ITEM*)pParam);
    }
    
    // Test SetComParam
    PDU_PARAM_ITEM param = {};
    param.ItemType = PDU_IT_PARAM;
    param.ComParamId = 0x10; // ISO15765_BS
    param.ComParamClass = PDU_PC_COM;
    param.ComParamDataType = PDU_PT_UNUM32;
    UNUM32 newValue = 8;
    param.pComParamData = &newValue;
    
    ret = cll->SetComParam(&param);
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "SetComParam returns success");
    
    // Verify it was set
    ret = cll->GetComParam(0x10, &pParam);
    TEST_ASSERT_EQ(ret, PDU_STATUS_NOERROR, "GetComParam after set returns success");
    
    if (pParam)
    {
        UNUM32 value = *(UNUM32*)pParam->pComParamData;
        TEST_ASSERT_EQ(value, 8, "BS value updated to 8");
        TestPDUDestroyItem((PDU_ITEM*)pParam);
    }
    
    return !g_testFailed;
}

// Test Delay ComPrimitive
bool TestDelayComPrimitive()
{
    std::cout << "\n=== Test Delay ComPrimitive ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.Time = 10; // 10ms delay
    
    UNUM32 hCoP = cll->StartComPrimitive(PDU_COPT_DELAY, 0, nullptr, &ctrlData, nullptr);
    
    TEST_ASSERT(hCoP != 0, "Delay CoP handle created");
    
    return !g_testFailed;
}

// Test ComLogicalLink event queue
bool TestEventQueue()
{
    std::cout << "\n=== Test Event Queue ===" << std::endl;
    g_testFailed = false;
    
    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);
    cll->RegisterEventCallback(TestEventCallback);
    
    // Start a simple CoP
    PDU_COP_CTRL_DATA ctrlData = {0};
    ctrlData.NumSendCycles = 1;
    ctrlData.NumReceiveCycles = 0;
    
    std::vector<UNUM8> canData = {0x01, 0x02, 0x03};
    UNUM32 hCoP = cll->StartComPrimitive(PDU_COPT_SENDRECV, 3, canData.data(), &ctrlData, nullptr);
    
    TEST_ASSERT(hCoP != 0, "CoP handle created");
    
    // Run the event loop briefly
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    
    // Check for events
    PDU_EVENT_ITEM* pEvt = nullptr;
    bool hasEvent = cll->GetEvent(pEvt);
    
    std::cout << "Event queue test: hasEvent=" << hasEvent << std::endl;
    
    if (pEvt)
    {
        TestPDUDestroyItem((PDU_ITEM*)pEvt);
    }
    
    return !g_testFailed;
}

// Test ComPrimitive with NULL control data (allowed by ISO 22900-2)
bool TestNullControlData()
{
    std::cout << "\n=== Test Null Control Data ===" << std::endl;
    g_testFailed = false;

    CANComPrimitive cop(PDU_COPT_SENDRECV, 0, nullptr, nullptr, nullptr, CAN);
    TEST_ASSERT(cop.getHandle() != 0, "CoP created with NULL pCopCtrlData");
    TEST_ASSERT_EQ((int)cop.GetStatus(), (int)PDU_COPST_IDLE, "Initial CoP status is IDLE");

    PDU_EVENT_ITEM* pEvt = nullptr;
    cop.Execute(pEvt);
    TEST_ASSERT(pEvt != nullptr && pEvt->ItemType == PDU_IT_STATUS, "EXECUTING status event generated");
    TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));

    pEvt = nullptr;
    cop.Finish(pEvt);
    TEST_ASSERT(pEvt != nullptr, "FINISHED status event generated");
    if (pEvt)
    {
        TEST_ASSERT_EQ(*(PDU_STATUS_DATA*)pEvt->pData, PDU_COPST_FINISHED, "Final status is FINISHED");
        TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
    }

    return !g_testFailed;
}

// Test that ComPrimitive deep-copies caller-owned TxFlag and expected response arrays
bool TestControlDataDeepCopy()
{
    std::cout << "\n=== Test Control Data Deep Copy ===" << std::endl;
    g_testFailed = false;

    unsigned long channelID = 0;
    auto cll = CreateTestCLL(CLL_CAN, channelID);

    UNUM8 mask[2] = { 0xFF, 0xFF };
    UNUM8 pattern[2] = { 0x7F, 0x10 };
    UNUM8 flags[4] = { 0, 0, 1, 0 };
    PDU_EXP_RESP_DATA expected = {};
    expected.AcceptanceId = 42;
    expected.NumMaskPatternBytes = 2;
    expected.pMaskData = mask;
    expected.pPatternData = pattern;

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    ctrl.NumReceiveCycles = 1;
    ctrl.NumPossibleExpectedResponses = 1;
    ctrl.pExpectedResponseArray = &expected;
    ctrl.TxFlag.NumFlagBytes = 4;
    ctrl.TxFlag.pFlagData = flags;

    std::vector<UNUM8> req = { 0x22, 0x10 };
    CANComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)req.size(), req.data(), &ctrl, nullptr, CAN);
    cop.SetRawMode(true);

    // Caller releases/overwrites its buffers immediately after PDUStartComPrimitive.
    memset(mask, 0, sizeof(mask));
    memset(pattern, 0, sizeof(pattern));
    memset(flags, 0, sizeof(flags));
    memset(&expected, 0, sizeof(expected));

    PASSTHRU_MSG rxMsg = {};
    rxMsg.ProtocolID = CAN;
    rxMsg.DataSize = 2;
    rxMsg.Data[0] = 0x7F;
    rxMsg.Data[1] = 0x10;
    g_mockDevice->PushRxMessage(channelID, rxMsg);

    PDU_EVENT_ITEM* pEvt = nullptr;
    long ret = cop.SendRecv(channelID, pEvt);
    TEST_ASSERT_EQ(ret, STATUS_NOERROR, "SendRecv succeeds after caller buffers are overwritten");
    if (pEvt)
    {
        PDU_RESULT_DATA* pRes = static_cast<PDU_RESULT_DATA*>(pEvt->pData);
        TEST_ASSERT_EQ(pRes->AcceptanceId, 42, "Deep-copied expected response still matches");
        TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
    }

    cll->Disconnect();
    return !g_testFailed;
}

// Regression test for the exported API path (catches lock-order deadlocks in PDUCreateComLogicalLink)
bool TestApiComLogicalLinkLifecycle()
{
    std::cout << "\n=== Test API ComLogicalLink Lifecycle ===" << std::endl;
    g_testFailed = false;

    TEST_ASSERT_EQ(PDUConstruct(nullptr, nullptr), PDU_STATUS_NOERROR, "PDUConstruct succeeds");
    TEST_ASSERT_EQ(PDUConstruct(nullptr, nullptr), PDU_ERR_SHARING_VIOLATION, "Second PDUConstruct rejected");

    UNUM32 protoId = 0;
    TEST_ASSERT_EQ(PDUGetObjectId(PDU_OBJT_PROTOCOL, (CHAR8*)"ISO_14230_3_on_ISO_14230_2", &protoId), PDU_STATUS_NOERROR, "PDUGetObjectId succeeds");
    TEST_ASSERT_EQ(PDUGetObjectId(PDU_OBJT_PROTOCOL, (CHAR8*)"ISO_14230_3_on_ISO_14230_2", &protoId), PDU_STATUS_NOERROR, "PDUGetObjectId is idempotent");

    TEST_ASSERT_EQ(PDUModuleConnect(0), PDU_STATUS_NOERROR, "PDUModuleConnect succeeds");

    PDU_RSC_DATA rscData = {};
    rscData.ProtocolId = protoId;
    UNUM32 hCLL = PDU_HANDLE_UNDEF;
    TEST_ASSERT_EQ(PDUCreateComLogicalLink(0, &rscData, 0, nullptr, &hCLL, nullptr), PDU_STATUS_NOERROR, "PDUCreateComLogicalLink succeeds");

    TEST_ASSERT_EQ(PDUConnect(0, hCLL), PDU_STATUS_NOERROR, "PDUConnect succeeds");

    T_PDU_STATUS status = PDU_MODST_NOT_AVAIL;
    TEST_ASSERT_EQ(PDUGetStatus(0, hCLL, PDU_HANDLE_UNDEF, &status, nullptr, nullptr), PDU_STATUS_NOERROR, "PDUGetStatus succeeds");
    TEST_ASSERT_EQ((int)status, (int)PDU_CLLST_ONLINE, "CLL is online");

    TEST_ASSERT_EQ(PDUDisconnect(0, hCLL), PDU_STATUS_NOERROR, "PDUDisconnect succeeds");
    TEST_ASSERT_EQ(PDUDestroyComLogicalLink(0, hCLL), PDU_STATUS_NOERROR, "PDUDestroyComLogicalLink succeeds");
    TEST_ASSERT_EQ(PDUModuleDisconnect(0), PDU_STATUS_NOERROR, "PDUModuleDisconnect succeeds");
    TEST_ASSERT_EQ(PDUDestruct(), PDU_STATUS_NOERROR, "PDUDestruct succeeds");

    return !g_testFailed;
}

// Test J2534-2 J1962_PINS pin selection from D-PDU pin data
bool TestJ2534PinSelection()
{
    std::cout << "\n=== Test J2534-2 Pin Selection ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA canPins[] = { { 3, 0x50 }, { 11, 0x51 } }; // CAN_H pin 3, CAN_L pin 11
    ComLogicalLink cll(1, 1, deviceID, CLL_ISO15765, nullptr, true, canPins, 2);
    TEST_ASSERT_EQ(cll.Connect(), STATUS_NOERROR, "J2534-2 CAN_PS connect succeeds");

    unsigned long channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)ISO15765_PS, "ISO15765_PS protocol used");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x030B, "J1962_PINS = 0x030B (3/11)");

    PDU_COP_CTRL_DATA ctrl = {};
    ctrl.NumSendCycles = 1;
    std::vector<UNUM8> frame = { 0x00, 0x00, 0x07, 0xFF, 0x02, 0x10, 0x01 };
    ISO15765ComPrimitive cop(PDU_COPT_SENDRECV, (UNUM32)frame.size(), frame.data(), &ctrl, nullptr, ISO15765);
    cop.SetRawMode(true);
    cop.SetJ2534ProtocolId(cll.GetJ2534ProtocolId());
    PDU_EVENT_ITEM* pEvt = nullptr;
    cop.SendRecv(channelID, pEvt);
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->txHistory.back().msg.ProtocolID,
        (unsigned long)ISO15765_PS, "TX message uses connected _PS ProtocolID");
    TestPDUDestroyItem(reinterpret_cast<PDU_ITEM*>(pEvt));
    cll.Disconnect();

    SetupMockJ2534();
    MockPassThruOpen(nullptr, &deviceID);
    PDU_PIN_DATA swPin[] = { { 1, 0x55 } }; // Single-wire CAN on pin 1
    ComLogicalLink swCll(1, 2, deviceID, CLL_ISO15765, nullptr, true, swPin, 1);
    TEST_ASSERT_EQ(swCll.Connect(), STATUS_NOERROR, "J2534-2 SW_ISO15765_PS connect succeeds");

    channelID = g_mockDevice->channels.begin()->first;
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->protocolID, (unsigned long)SW_ISO15765_PS, "SW_ISO15765_PS protocol used");
    TEST_ASSERT_EQ(g_mockDevice->channels[channelID]->config[J1962_PINS], (unsigned long)0x0100, "J1962_PINS = 0x0100 (SWCAN pin 1)");
    swCll.Disconnect();

    return !g_testFailed;
}

// Test sharing one J2534 channel when multiple CLLs request the same J1962 pins
bool TestSharedPinChannel()
{
    std::cout << "\n=== Test Shared Pin Channel ===" << std::endl;
    g_testFailed = false;

    SetupMockJ2534();
    unsigned long deviceID = 0;
    MockPassThruOpen(nullptr, &deviceID);

    PDU_PIN_DATA pins[] = { { 6, 0x50 }, { 14, 0x51 } };
    ComLogicalLink first(1, 1, deviceID, CLL_ISO15765, nullptr, true, pins, 2);
    ComLogicalLink second(1, 2, deviceID, CLL_ISO15765, nullptr, true, pins, 2);
    TEST_ASSERT_EQ(first.Connect(), STATUS_NOERROR, "First CLL connects");
    TEST_ASSERT_EQ(second.Connect(), STATUS_NOERROR, "Second CLL shares the pin channel");
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "Only one J2534 channel remains open");
    TEST_ASSERT_EQ(g_mockDevice->channels.begin()->second->config[J1962_PINS],
        (unsigned long)0x060E, "Shared channel keeps J1962_PINS = 0x060E");

    second.Disconnect();
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 1, "Channel stays open for first CLL");
    first.Disconnect();
    TEST_ASSERT_EQ((int)g_mockDevice->channels.size(), 0, "Channel closes after last CLL disconnects");

    return !g_testFailed;
}

// Main test runner
int main()
{
    std::cout << "Starting D-PDU Passthru Unit Tests..." << std::endl;
    std::cout.flush();
    
    int passed = 0;
    int failed = 0;
    
    // Simple test to verify test runner works
    auto simpleTest = []() -> bool {
        std::cout << "  Simple test running..." << std::endl;
        std::cout.flush();
        return true;
    };
    
    auto runTest = [&](bool (*testFunc)(), const char* name) {
        std::cout << "\n>>> Running " << name << " <<<" << std::endl;
        std::cout << "  Calling test function..." << std::endl;
        std::cout.flush();
        g_testFailed = false;
        try {
            std::cout << "  About to call testFunc()" << std::endl;
            std::cout.flush();
            bool result = testFunc();
            std::cout << "  testFunc() returned: " << result << std::endl;
            std::cout.flush();
            if (result) {
                passed++;
                std::cout << ">>> " << name << " PASSED <<<" << std::endl;
            } else {
                failed++;
                std::cout << ">>> " << name << " FAILED <<<" << std::endl;
            }
        } catch (const std::exception& e) {
            failed++;
            std::cerr << ">>> " << name << " EXCEPTION: " << e.what() << std::endl;
        } catch (...) {
            failed++;
            std::cerr << ">>> " << name << " UNKNOWN EXCEPTION" << std::endl;
        }
        std::cout.flush();
        std::cerr.flush();
    };
    
    runTest(simpleTest, "Simple Test");
    runTest(TestJ2534PinSelection, "J2534-2 Pin Selection");
    runTest(TestSharedPinChannel, "Shared Pin Channel");
    runTest(TestApiComLogicalLinkLifecycle, "API ComLogicalLink Lifecycle");
    runTest(TestNullControlData, "Null Control Data");
    runTest(TestControlDataDeepCopy, "Control Data Deep Copy");
    runTest(TestISO15765_FirstFrame, "ISO15765 First Frame");
    runTest(TestISO15765_MultiFrame, "ISO15765 Multi-Frame");
    runTest(TestISO14230_Checksum, "ISO14230 Checksum");
    runTest(TestCAN_ComPrimitive, "CAN ComPrimitive");
    runTest(TestExpectedResponse, "Expected Response Matching");
    runTest(TestTxFlags, "TxFlag Handling");
    runTest(TestComParams, "ComParam Get/Set");
    runTest(TestDelayComPrimitive, "Delay ComPrimitive");
    runTest(TestEventQueue, "Event Queue");
    
    std::cout << "\n===================" << std::endl;
    std::cout << "Results: " << passed << " passed, " << failed << " failed" << std::endl;
    std::cout << "===================" << std::endl;
    std::cout.flush();
    
    TeardownMockJ2534();
    
    return failed > 0 ? 1 : 0;
}