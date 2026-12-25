#include "MockJ2534.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <algorithm>

MockDevice* g_mockDevice = nullptr;

void MockDevice::SetError(const char* fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    char buffer[256];
    vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    lastError = buffer;
}

void MockDevice::PushRxMessage(unsigned long channelID, const PASSTHRU_MSG& msg)
{
    auto it = channels.find(channelID);
    if (it != channels.end())
    {
        it->second->rxQueue.push(msg);
    }
}

const std::vector<MockMessage>& MockDevice::GetTxHistory(unsigned long channelID) const
{
    static std::vector<MockMessage> empty;
    auto it = channels.find(channelID);
    if (it != channels.end())
    {
        return it->second->txHistory;
    }
    return empty;
}

long J2534_API MockPassThruOpen(void* pName, unsigned long* pDeviceID)
{
    if (g_mockDevice == nullptr)
    {
        g_mockDevice = new MockDevice();
    }
    g_mockDevice->deviceID = 1;
    *pDeviceID = g_mockDevice->deviceID;
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruClose(unsigned long DeviceID)
{
    if (g_mockDevice && g_mockDevice->deviceID == DeviceID)
    {
        delete g_mockDevice;
        g_mockDevice = nullptr;
    }
    return STATUS_NOERROR;
}

long J2534_API MockPassThruConnect(unsigned long DeviceID, unsigned long ProtocolID, unsigned long Flags, unsigned long BaudRate, unsigned long* pChannelID)
{
    std::cout << "  MockPassThruConnect: DeviceID=" << DeviceID << ", ProtocolID=" << ProtocolID << std::endl;
    if (g_mockDevice == nullptr || g_mockDevice->deviceID != DeviceID)
    {
        std::cout << "  MockPassThruConnect: Invalid device ID" << std::endl;
        return ERR_INVALID_DEVICE_ID;
    }
    
    unsigned long channelID = g_mockDevice->nextChannelID++;
    auto channel = std::make_unique<MockChannel>(channelID, ProtocolID, Flags, BaudRate);
    
    // Set default config based on protocol
    if (ProtocolID == ISO15765)
    {
        channel->config[ISO15765_BS] = 0;
        channel->config[ISO15765_STMIN] = 0;
        channel->config[BS_TX] = 0;
        channel->config[STMIN_TX] = 0;
    }
    
    *pChannelID = channelID;
    g_mockDevice->channels[channelID] = std::move(channel);
    g_mockDevice->ClearError();
    std::cout << "  MockPassThruConnect: Success, channelID=" << channelID << std::endl;
    return STATUS_NOERROR;
}

long J2534_API MockPassThruDisconnect(unsigned long ChannelID)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    g_mockDevice->channels.erase(it);
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruReadMsgs(unsigned long ChannelID, PASSTHRU_MSG* pMsg, unsigned long* pNumMsgs, unsigned long Timeout)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    unsigned long requested = *pNumMsgs;
    unsigned long read = 0;
    
    for (unsigned long i = 0; i < requested; ++i)
    {
        if (it->second->rxQueue.empty())
        {
            break;
        }
        
        pMsg[read] = it->second->rxQueue.front();
        it->second->rxQueue.pop();
        read++;
    }
    
    *pNumMsgs = read;
    
    if (read == 0)
    {
        return ERR_TIMEOUT;
    }
    
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruWriteMsgs(unsigned long ChannelID, PASSTHRU_MSG* pMsg, unsigned long* pNumMsgs, unsigned long Timeout)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    unsigned long written = 0;
    unsigned long requested = *pNumMsgs;
    
    for (unsigned long i = 0; i < requested; ++i)
    {
        MockMessage m;
        m.msg = pMsg[i];
        m.isTx = true;
        it->second->txHistory.push_back(m);
        written++;
        
        // Simulate flow control for ISO15765
        if (it->second->protocolID == ISO15765 && it->second->hasFlowControlFilter)
        {
            // Check if this is a First Frame (PCI = 0x10)
            if (pMsg[i].DataSize > 0 && (pMsg[i].Data[0] & 0xF0) == 0x10)
            {
                // Send Flow Control response automatically
                PASSTHRU_MSG fcMsg = it->second->flowControlMsg;
                fcMsg.RxStatus = 0; // Received message
                it->second->rxQueue.push(fcMsg);
            }
        }
    }
    
    *pNumMsgs = written;
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruStartMsgFilter(unsigned long ChannelID, unsigned long FilterType, PASSTHRU_MSG* pMaskMsg, PASSTHRU_MSG* pPatternMsg, PASSTHRU_MSG* pFlowControlMsg, unsigned long* pFilterID)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    unsigned long filterID = g_mockDevice->nextFilterID++;
    
    MockChannel::Filter filter;
    filter.id = filterID;
    filter.type = FilterType;
    if (pMaskMsg) filter.mask = *pMaskMsg;
    if (pPatternMsg) filter.pattern = *pPatternMsg;
    
    it->second->filters[filterID] = filter;
    
    if (FilterType == FLOW_CONTROL_FILTER && pFlowControlMsg)
    {
        it->second->hasFlowControlFilter = true;
        it->second->flowControlMsg = *pFlowControlMsg;
    }
    
    *pFilterID = filterID;
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruStopMsgFilter(unsigned long ChannelID, unsigned long FilterID)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    it->second->filters.erase(FilterID);
    
    if (it->second->filters.empty())
    {
        it->second->hasFlowControlFilter = false;
    }
    
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruIoctl(unsigned long ChannelID, unsigned long IoctlID, void* pInput, void* pOutput)
{
    if (g_mockDevice == nullptr)
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    auto it = g_mockDevice->channels.find(ChannelID);
    if (it == g_mockDevice->channels.end())
    {
        return ERR_INVALID_CHANNEL_ID;
    }
    
    switch (IoctlID)
    {
        case GET_CONFIG:
        {
            SCONFIG_LIST* list = (SCONFIG_LIST*)pOutput;
            if (list && list->ConfigPtr && list->NumOfParams > 0)
            {
                for (unsigned long i = 0; i < list->NumOfParams; ++i)
                {
                    auto cit = it->second->config.find(list->ConfigPtr[i].Parameter);
                    if (cit != it->second->config.end())
                    {
                        list->ConfigPtr[i].Value = cit->second;
                    }
                }
            }
            break;
        }
        case SET_CONFIG:
        {
            SCONFIG_LIST* list = (SCONFIG_LIST*)pInput;
            if (list && list->ConfigPtr && list->NumOfParams > 0)
            {
                for (unsigned long i = 0; i < list->NumOfParams; ++i)
                {
                    if (list->ConfigPtr[i].Parameter == J1962_PINS && list->ConfigPtr[i].Value != 0)
                    {
                        unsigned long requested = list->ConfigPtr[i].Value;
                        for (const auto& other : g_mockDevice->channels)
                        {
                            if (other.first == ChannelID) continue;
                            auto cit = other.second->config.find(J1962_PINS);
                            if (cit != other.second->config.end())
                            {
                                unsigned long used = cit->second;
                                unsigned char rp = (requested >> 8) & 0xFF, rs = requested & 0xFF;
                                unsigned char up = (used >> 8) & 0xFF, us = used & 0xFF;
                                if (rp == up || rp == us || rs == up || rs == us)
                                {
                                    g_mockDevice->SetError("ERR_PIN_IN_USE");
                                    return ERR_PIN_IN_USE;
                                }
                            }
                        }
                    }
                    it->second->config[list->ConfigPtr[i].Parameter] = list->ConfigPtr[i].Value;
                }
            }
            break;
        }
        case CLEAR_RX_BUFFER:
            while (!it->second->rxQueue.empty())
            {
                it->second->rxQueue.pop();
            }
            break;
        case FAST_INIT:
            if (pOutput)
            {
                PASSTHRU_MSG* rxMsg = static_cast<PASSTHRU_MSG*>(pOutput);
                memset(rxMsg, 0, sizeof(*rxMsg));
                if (!it->second->rxQueue.empty())
                {
                    *rxMsg = it->second->rxQueue.front();
                    it->second->rxQueue.pop();
                }
            }
            break;
        case READ_VBATT:
            if (pOutput)
            {
                *(unsigned long*)pOutput = 12000; // 12V
            }
            break;
        default:
            return ERR_INVALID_IOCTL_ID;
    }
    
    g_mockDevice->ClearError();
    return STATUS_NOERROR;
}

long J2534_API MockPassThruGetLastError(char* pErrorDescription)
{
    if (g_mockDevice && !g_mockDevice->lastError.empty())
    {
        strcpy(pErrorDescription, g_mockDevice->lastError.c_str());
    }
    else
    {
        strcpy(pErrorDescription, "No error");
    }
    return STATUS_NOERROR;
}

void SetupMockJ2534()
{
    // Function pointers are set by the test code
    // This just ensures the mock device exists
    if (g_mockDevice == nullptr)
    {
        g_mockDevice = new MockDevice();
    }
}

void TeardownMockJ2534()
{
    if (g_mockDevice)
    {
        delete g_mockDevice;
        g_mockDevice = nullptr;
    }
}