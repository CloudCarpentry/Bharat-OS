// SPDX-License-Identifier: MIT
#include "xhci.h"

const char *bh_xhci_status_string(bh_xhci_status_t status)
{
    switch (status) {
    case BH_XHCI_OK: return "OK";
    case BH_XHCI_IN_PROGRESS: return "IN_PROGRESS";
    case BH_XHCI_ERR_INVALID_ARG: return "INVALID_ARG";
    case BH_XHCI_ERR_ALIGNMENT: return "ALIGNMENT";
    case BH_XHCI_ERR_RESERVED: return "RESERVED";
    case BH_XHCI_ERR_LENGTH: return "LENGTH";
    case BH_XHCI_ERR_TYPE: return "TYPE";
    case BH_XHCI_ERR_CYCLE: return "CYCLE";
    case BH_XHCI_ERR_ENDPOINT: return "ENDPOINT";
    case BH_XHCI_ERR_SLOT: return "SLOT";
    case BH_XHCI_ERR_OVERFLOW: return "OVERFLOW";
    case BH_XHCI_ERR_RING_FULL: return "RING_FULL";
    case BH_XHCI_ERR_RING_EMPTY: return "RING_EMPTY";
    case BH_XHCI_ERR_NOT_FOUND: return "NOT_FOUND";
    case BH_XHCI_ERR_BAD_STATE: return "BAD_STATE";
    case BH_XHCI_ERR_STALE: return "STALE";
    case BH_XHCI_ERR_DUPLICATE: return "DUPLICATE";
    case BH_XHCI_ERR_UNKNOWN: return "UNKNOWN";
    case BH_XHCI_ERR_NO_SPACE: return "NO_SPACE";
    case BH_XHCI_ERR_TIMEOUT: return "TIMEOUT";
    case BH_XHCI_ERR_CANCELLED: return "CANCELLED";
    case BH_XHCI_ERR_DISCONNECTED: return "DISCONNECTED";
    case BH_XHCI_ERR_RESET: return "RESET";
    case BH_XHCI_ERR_ADDRESS_DEVICE_REQUIRED: return "ADDRESS_DEVICE_REQUIRED";
    case BH_XHCI_ERR_EVENT_RING_FULL: return "EVENT_RING_FULL";
    case BH_XHCI_ERR_UNSUPPORTED: return "UNSUPPORTED";
    case BH_XHCI_ERR_COMPLETION_CODE: return "COMPLETION_CODE";
    case BH_XHCI_ERR_DATA_BUFFER: return "DATA_BUFFER";
    case BH_XHCI_ERR_BABBLE: return "BABBLE";
    case BH_XHCI_ERR_USB_TRANSACTION: return "USB_TRANSACTION";
    case BH_XHCI_ERR_TRB: return "TRB";
    case BH_XHCI_ERR_STALL: return "STALL";
    case BH_XHCI_ERR_RESOURCE: return "RESOURCE";
    case BH_XHCI_ERR_NO_SLOTS: return "NO_SLOTS";
    case BH_XHCI_ERR_SLOT_NOT_ENABLED: return "SLOT_NOT_ENABLED";
    case BH_XHCI_ERR_ENDPOINT_NOT_ENABLED: return "ENDPOINT_NOT_ENABLED";
    case BH_XHCI_ERR_PARAMETER: return "PARAMETER";
    case BH_XHCI_ERR_CONTEXT_STATE: return "CONTEXT_STATE";
    case BH_XHCI_ERR_STOPPED: return "STOPPED";
    case BH_XHCI_ERR_ABORTED: return "ABORTED";
    case BH_XHCI_ERR_PROTOCOL: return "PROTOCOL";
    case BH_XHCI_ERR_IO: return "IO";
    default: return "UNKNOWN_STATUS";
    }
}

bool bh_xhci_completion_code_known(uint8_t code)
{
    if (code >= 1u && code <= 28u) {
        return code != 29u;
    }
    if (code >= 31u && code <= 36u) {
        return true;
    }
    if (code >= 192u) {
        /* Vendor-defined ranges (192..223 error, 224..255 informational). */
        return true;
    }
    return false;
}

const char *bh_xhci_completion_code_string(uint8_t code)
{
    switch (code) {
    case BH_XHCI_CC_INVALID: return "Invalid";
    case BH_XHCI_CC_SUCCESS: return "Success";
    case BH_XHCI_CC_DATA_BUFFER_ERROR: return "Data Buffer Error";
    case BH_XHCI_CC_BABBLE: return "Babble Detected";
    case BH_XHCI_CC_USB_TRANSACTION_ERROR: return "USB Transaction Error";
    case BH_XHCI_CC_TRB_ERROR: return "TRB Error";
    case BH_XHCI_CC_STALL_ERROR: return "Stall Error";
    case BH_XHCI_CC_RESOURCE_ERROR: return "Resource Error";
    case BH_XHCI_CC_BANDWIDTH_ERROR: return "Bandwidth Error";
    case BH_XHCI_CC_NO_SLOTS_AVAILABLE: return "No Slots Available";
    case BH_XHCI_CC_INVALID_STREAM_TYPE: return "Invalid Stream Type";
    case BH_XHCI_CC_SLOT_NOT_ENABLED: return "Slot Not Enabled";
    case BH_XHCI_CC_ENDPOINT_NOT_ENABLED: return "Endpoint Not Enabled";
    case BH_XHCI_CC_SHORT_PACKET: return "Short Packet";
    case BH_XHCI_CC_RING_UNDERRUN: return "Ring Underrun";
    case BH_XHCI_CC_RING_OVERRUN: return "Ring Overrun";
    case BH_XHCI_CC_VF_EVENT_RING_FULL: return "VF Event Ring Full";
    case BH_XHCI_CC_PARAMETER_ERROR: return "Parameter Error";
    case BH_XHCI_CC_BANDWIDTH_OVERRUN: return "Bandwidth Overrun";
    case BH_XHCI_CC_CONTEXT_STATE_ERROR: return "Context State Error";
    case BH_XHCI_CC_NO_PING_RESPONSE: return "No Ping Response";
    case BH_XHCI_CC_EVENT_RING_FULL: return "Event Ring Full";
    case BH_XHCI_CC_INCOMPATIBLE_DEVICE: return "Incompatible Device";
    case BH_XHCI_CC_MISSED_SERVICE: return "Missed Service";
    case BH_XHCI_CC_COMMAND_RING_STOPPED: return "Command Ring Stopped";
    case BH_XHCI_CC_COMMAND_ABORTED: return "Command Aborted";
    case BH_XHCI_CC_STOPPED: return "Stopped";
    case BH_XHCI_CC_STOPPED_LENGTH_INVALID: return "Stopped - Length Invalid";
    case BH_XHCI_CC_STOPPED_SHORT_PACKET: return "Stopped - Short Packet";
    case BH_XHCI_CC_MAX_EXIT_LATENCY: return "Max Exit Latency Too Large";
    case BH_XHCI_CC_ISOCH_BUFFER_OVERRUN: return "Isoch Buffer Overrun";
    case BH_XHCI_CC_EVENT_LOST: return "Event Lost";
    case BH_XHCI_CC_UNDEFINED_ERROR: return "Undefined Error";
    case BH_XHCI_CC_INVALID_STREAM_ID: return "Invalid Stream ID";
    case BH_XHCI_CC_SECONDARY_BANDWIDTH_ERROR: return "Secondary Bandwidth Error";
    case BH_XHCI_CC_SPLIT_TRANSACTION_ERROR: return "Split Transaction Error";
    default: return "Unknown Completion Code";
    }
}

bh_xhci_status_t bh_xhci_completion_code_to_status(uint8_t code)
{
    switch (code) {
    case BH_XHCI_CC_SUCCESS:
    case BH_XHCI_CC_SHORT_PACKET:
        return BH_XHCI_OK;
    case BH_XHCI_CC_DATA_BUFFER_ERROR:
        return BH_XHCI_ERR_DATA_BUFFER;
    case BH_XHCI_CC_BABBLE:
        return BH_XHCI_ERR_BABBLE;
    case BH_XHCI_CC_USB_TRANSACTION_ERROR:
        return BH_XHCI_ERR_USB_TRANSACTION;
    case BH_XHCI_CC_TRB_ERROR:
        return BH_XHCI_ERR_TRB;
    case BH_XHCI_CC_STALL_ERROR:
        return BH_XHCI_ERR_STALL;
    case BH_XHCI_CC_RESOURCE_ERROR:
        return BH_XHCI_ERR_RESOURCE;
    case BH_XHCI_CC_NO_SLOTS_AVAILABLE:
        return BH_XHCI_ERR_NO_SLOTS;
    case BH_XHCI_CC_SLOT_NOT_ENABLED:
        return BH_XHCI_ERR_SLOT_NOT_ENABLED;
    case BH_XHCI_CC_ENDPOINT_NOT_ENABLED:
        return BH_XHCI_ERR_ENDPOINT_NOT_ENABLED;
    case BH_XHCI_CC_PARAMETER_ERROR:
        return BH_XHCI_ERR_PARAMETER;
    case BH_XHCI_CC_CONTEXT_STATE_ERROR:
        return BH_XHCI_ERR_CONTEXT_STATE;
    case BH_XHCI_CC_COMMAND_RING_STOPPED:
        return BH_XHCI_ERR_STOPPED;
    case BH_XHCI_CC_COMMAND_ABORTED:
        return BH_XHCI_ERR_ABORTED;
    case BH_XHCI_CC_STOPPED:
    case BH_XHCI_CC_STOPPED_LENGTH_INVALID:
    case BH_XHCI_CC_STOPPED_SHORT_PACKET:
        return BH_XHCI_ERR_STOPPED;
    case BH_XHCI_CC_EVENT_RING_FULL:
        return BH_XHCI_ERR_EVENT_RING_FULL;
    case BH_XHCI_CC_INVALID:
        return BH_XHCI_ERR_COMPLETION_CODE;
    case BH_XHCI_CC_BANDWIDTH_ERROR:
    case BH_XHCI_CC_INVALID_STREAM_TYPE:
    case BH_XHCI_CC_RING_UNDERRUN:
    case BH_XHCI_CC_RING_OVERRUN:
    case BH_XHCI_CC_VF_EVENT_RING_FULL:
    case BH_XHCI_CC_BANDWIDTH_OVERRUN:
    case BH_XHCI_CC_NO_PING_RESPONSE:
    case BH_XHCI_CC_INCOMPATIBLE_DEVICE:
    case BH_XHCI_CC_MISSED_SERVICE:
    case BH_XHCI_CC_ISOCH_BUFFER_OVERRUN:
    case BH_XHCI_CC_EVENT_LOST:
    case BH_XHCI_CC_UNDEFINED_ERROR:
    case BH_XHCI_CC_INVALID_STREAM_ID:
    case BH_XHCI_CC_SECONDARY_BANDWIDTH_ERROR:
    case BH_XHCI_CC_SPLIT_TRANSACTION_ERROR:
        return BH_XHCI_ERR_PROTOCOL;
    default:
        if (code >= 192u) {
            return (code >= 224u) ? BH_XHCI_ERR_PROTOCOL : BH_XHCI_ERR_IO;
        }
        return BH_XHCI_ERR_COMPLETION_CODE;
    }
}
