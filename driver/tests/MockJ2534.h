#pragma once

/*
 * Mock J2534 API for unit testing
 * Provides in-memory simulation of J2534 device behavior
 */

#include <vector>
#include <queue>
#include <mutex>
#include <map>
#include <string>
#include <functional>
#include <iostream>
#include <memory>

#include "j2534/j2534_v0404.h"

// Forward declarations
struct MockChannel;
struct MockDevice;

extern MockDevice* g_mockDevice;

struct MockMessage
{
    PASSTHRU_MSG msg;
    bool isTx;  // true = TX (sent by client), false = RX (received by client)
};

struct MockChannel
{
    unsigned long channelID;
    unsigned long protocolID;
    unsigned long flags;
    unsigned long baudRate;
    
    std::queue<PASSTHRU_MSG> rxQueue;  // Messages to be read by client
    std::vector<MockMessage> txHistory; // Messages sent by client
    
    // Flow control filter
    bool hasFlowControlFilter = false;
    PASSTHRU_MSG flowControlMsg;
    
    // Configuration
    std::map<unsigned long, unsigned long> config;
    
    // Filters
    struct Filter
    {
        unsigned long id;
        unsigned long type;
        PASSTHRU_MSG mask;
        PASSTHRU_MSG pattern;
    };
    std::map<unsigned long, Filter> filters;
    
    MockChannel(unsigned long id, unsigned long proto, unsigned long fl, unsigned long baud)
        : channelID(id), protocolID(proto), flags(fl), baudRate(baud) {}
};

struct MockDevice
{
    unsigned long deviceID;
    std::map<unsigned long, std::unique_ptr<MockChannel>> channels;
    unsigned long nextChannelID = 1;
    unsigned long nextFilterID = 1;
    std::string lastError;
    
    MockDevice() : deviceID(0) {}
    
    void SetError(const char* fmt, ...);
    void ClearError() { lastError.clear(); }
    
    // Simulate receiving a message (from ECU)
    void PushRxMessage(unsigned long channelID, const PASSTHRU_MSG& msg);
    
    // Get transmitted message history
    const std::vector<MockMessage>& GetTxHistory(unsigned long channelID) const;
};

// Mock J2534 API functions
long J2534_API MockPassThruOpen(void* pName, unsigned long* pDeviceID);
long J2534_API MockPassThruClose(unsigned long DeviceID);
long J2534_API MockPassThruConnect(unsigned long DeviceID, unsigned long ProtocolID, unsigned long Flags, unsigned long BaudRate, unsigned long* pChannelID);
long J2534_API MockPassThruDisconnect(unsigned long ChannelID);
long J2534_API MockPassThruReadMsgs(unsigned long ChannelID, PASSTHRU_MSG* pMsg, unsigned long* pNumMsgs, unsigned long Timeout);
long J2534_API MockPassThruWriteMsgs(unsigned long ChannelID, PASSTHRU_MSG* pMsg, unsigned long* pNumMsgs, unsigned long Timeout);
long J2534_API MockPassThruStartMsgFilter(unsigned long ChannelID, unsigned long FilterType, PASSTHRU_MSG* pMaskMsg, PASSTHRU_MSG* pPatternMsg, PASSTHRU_MSG* pFlowControlMsg, unsigned long* pFilterID);
long J2534_API MockPassThruStopMsgFilter(unsigned long ChannelID, unsigned long FilterID);
long J2534_API MockPassThruIoctl(unsigned long ChannelID, unsigned long IoctlID, void* pInput, void* pOutput);
long J2534_API MockPassThruGetLastError(char* pErrorDescription);

// Helper to set up function pointers for testing
void SetupMockJ2534();
void TeardownMockJ2534();