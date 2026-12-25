/*
**
** Copyright (C) 2020 Ashcon Mohseninia
** Author: Ashcon Mohseninia <ashcon50@gmail.com>
**
** This library is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published
** by the Free Software Foundation, either version 3 of the License, or (at
** your option) any later version.
**
** This library is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
** Lesser General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public
** License along with this library; if not, <http://www.gnu.org/licenses/>.
**
*/

#pragma once
#include "pdu_api.h"
#include <string>

// Helpers shared between the D-PDU API entry points and ComLogicalLink (C++ linkage).
bool GetPduObjectShortname(UNUM32 objectId, std::string& shortname);
UNUM32 RegisterPduObject(T_PDU_OBJT objectType, const char* shortname);
void* GetPduApiTag();
UNUM32 GetConnectedModuleHandle();

// MinGW does not use a .def file at link time; dllexport plus -Wl,--kill-at
// produces the undecorated exports expected by the D-PDU API loader.
#if defined(__MINGW32__) && defined(DRIVER_EXPORTS)
#define PDU_EXPORT __declspec(dllexport)
#else
#define PDU_EXPORT
#endif

extern "C"
{
	PDU_EXPORT T_PDU_ERROR __stdcall PDUConstruct(CHAR8* OptionStr, void* pAPITag);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUDestruct();
	PDU_EXPORT T_PDU_ERROR __stdcall PDUModuleConnect(UNUM32 hMod);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUModuleDisconnect(UNUM32 hMod);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetTimestamp(UNUM32 hMod, UNUM32* pTimestamp);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUIoCtl(UNUM32 hMod, UNUM32 hCLL, UNUM32 IoCtlCommandId, PDU_DATA_ITEM* pInputData, PDU_DATA_ITEM** pOutputData);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetVersion(UNUM32 hMod, PDU_VERSION_DATA* pVersionData);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetStatus(UNUM32 hMod, UNUM32 hCLL, UNUM32 hCoP, T_PDU_STATUS* pStatusCode, UNUM32* pTimestamp, UNUM32* pExtraInfo);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetLastError(UNUM32 hMod, UNUM32 hCLL, T_PDU_ERR_EVT* pErrorCode, UNUM32* phCoP, UNUM32* pTimestamp, UNUM32* pExtraErrorInfo);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetResourceStatus(PDU_RSC_STATUS_ITEM* pResourceStatus);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUCreateComLogicalLink(UNUM32 hMod, PDU_RSC_DATA* pRscData, UNUM32 resourceId, void* pCllTag, UNUM32* phCLL, PDU_FLAG_DATA* CllCreateFlag);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUDestroyComLogicalLink(UNUM32 hMod, UNUM32 hCLL);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUConnect(UNUM32 hMod, UNUM32 hCLL);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUDisconnect(UNUM32 hMod, UNUM32 hCLL);
	PDU_EXPORT T_PDU_ERROR __stdcall PDULockResource(UNUM32 hMod, UNUM32 hCLL, UNUM32 LockMask);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUUnlockResource(UNUM32 hMod, UNUM32 hCLL, UNUM32 LockMask);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetComParam(UNUM32 hMod, UNUM32 hCLL, UNUM32 ParamId, PDU_PARAM_ITEM** pParamItem);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUSetComParam(UNUM32 hMod, UNUM32 hCLL, PDU_PARAM_ITEM* pParamItem);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUStartComPrimitive(UNUM32 hMod, UNUM32 hCLL, UNUM32 CoPType, UNUM32 CoPDataSize, UNUM8* pCoPData, PDU_COP_CTRL_DATA* pCopCtrlData, void* pCoPTag, UNUM32* phCoP);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUCancelComPrimitive(UNUM32 hMod, UNUM32 hCLL, UNUM32 hCoP);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetEventItem(UNUM32 hMod, UNUM32 hCLL, PDU_EVENT_ITEM** pEventItem);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUDestroyItem(PDU_ITEM* pItem);
	PDU_EXPORT T_PDU_ERROR __stdcall PDURegisterEventCallback(UNUM32 hMod, UNUM32 hCLL, CALLBACKFNC EventCallbackFunction);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetObjectId(T_PDU_OBJT pduObjectType, CHAR8* pShortname, UNUM32* pPduObjectId);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetModuleIds(PDU_MODULE_ITEM** pModuleIdList);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetResourceIds(UNUM32 hMod, PDU_RSC_DATA* pResourceIdData, PDU_RSC_ID_ITEM** pResourceIdList);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetConflictingResources(UNUM32 resourceId, PDU_MODULE_ITEM* pInputModuleList, PDU_RSC_CONFLICT_ITEM** pOutputConflictList);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUGetUniqueRespIdTable(UNUM32 hMod, UNUM32 hCLL, PDU_UNIQUE_RESP_ID_TABLE_ITEM** pUniqueRespIdTable);
	PDU_EXPORT T_PDU_ERROR __stdcall PDUSetUniqueRespIdTable(UNUM32 hMod, UNUM32 hCLL, PDU_UNIQUE_RESP_ID_TABLE_ITEM* pUniqueRespIdTable);
}
