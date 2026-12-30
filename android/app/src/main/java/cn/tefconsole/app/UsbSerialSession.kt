package cn.tefconsole.app

import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
import android.hardware.usb.UsbInterface
import android.hardware.usb.UsbManager
import android.util.Log
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Android USB Host CDC ACM bridge. Java owns USB permissions and bulk
 * endpoints; all protocol/state logic stays in the C++ core via QueueTransport.
 */
class UsbSerialSession(
    private val manager: UsbManager,
    private val device: UsbDevice,
    private val handle: Long,
) {
    val deviceName: String
        get() = device.deviceName

    private var connection: UsbDeviceConnection? = null
    private var dataInterface: UsbInterface? = null
    private var controlInterface: UsbInterface? = null
    private var controlClaimed = false
    private var inEndpoint: UsbEndpoint? = null
    private var outEndpoint: UsbEndpoint? = null
    private val running = AtomicBoolean(false)
    private var reader: Thread? = null
    private var writer: Thread? = null

    fun start(): Boolean {
        if (running.get()) return true
        val conn = manager.openDevice(device) ?: return false
        connection = conn

        var foundData: UsbInterface? = null
        var foundComm: UsbInterface? = null
        var inEp: UsbEndpoint? = null
        var outEp: UsbEndpoint? = null
        for (i in 0 until device.interfaceCount) {
            val iface = device.getInterface(i) ?: continue
            if (iface.interfaceClass == UsbConstants.USB_CLASS_COMM) {
                foundComm = iface
            }
            var ifaceIn: UsbEndpoint? = null
            var ifaceOut: UsbEndpoint? = null
            for (e in 0 until iface.endpointCount) {
                val ep = iface.getEndpoint(e) ?: continue
                if (ep.type != UsbConstants.USB_ENDPOINT_XFER_BULK) continue
                if (ep.direction == UsbConstants.USB_DIR_IN && ifaceIn == null) {
                    ifaceIn = ep
                } else if (ep.direction == UsbConstants.USB_DIR_OUT && ifaceOut == null) {
                    ifaceOut = ep
                }
            }
            if (ifaceIn != null && ifaceOut != null) {
                val preferData = iface.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA
                if (foundData == null || (preferData &&
                        foundData.interfaceClass != UsbConstants.USB_CLASS_CDC_DATA)) {
                    foundData = iface
                    inEp = ifaceIn
                    outEp = ifaceOut
                }
            }
        }
        if (foundData == null || inEp == null || outEp == null) {
            Log.w(TAG, "no bulk CDC endpoints on ${device.deviceName}")
            conn.close()
            connection = null
            return false
        }
        val data = foundData
        if (!conn.claimInterface(data, true)) {
            Log.w(TAG, "claimInterface(${data.id}) failed")
            conn.close()
            connection = null
            return false
        }
        var claimedControl = false
        if (foundComm != null && foundComm.id != data.id) {
            if (conn.claimInterface(foundComm, true)) {
                claimedControl = true
            } else {
                Log.w(TAG, "claimInterface(control ${foundComm.id}) failed; using data interface")
            }
        }
        val controlIndex = if (claimedControl && foundComm != null) {
            foundComm.id
        } else {
            data.id
        }
        configureCdcLine(conn, controlIndex)
        dataInterface = data
        controlInterface = if (claimedControl) foundComm else null
        controlClaimed = claimedControl
        inEndpoint = inEp
        outEndpoint = outEp
        connection = conn
        running.set(true)

        reader = Thread {
            val buffer = ByteArray(512)
            while (running.get()) {
                val n = try {
                    conn.bulkTransfer(inEp, buffer, buffer.size, 100)
                } catch (t: Throwable) {
                    Log.w(TAG, "bulk read error", t)
                    -1
                }
                if (n > 0) {
                    NativeBridge.nativeFeedRx(handle, buffer, n)
                } else if (n < 0 && !running.get()) {
                    break
                }
            }
        }.apply { name = "tef-usb-rx"; start() }

        writer = Thread {
            while (running.get()) {
                val tx = try {
                    NativeBridge.nativeTakeTx(handle)
                } catch (t: Throwable) {
                    ByteArray(0)
                }
                if (tx.isNotEmpty()) {
                    val sent = try {
                        conn.bulkTransfer(outEp, tx, tx.size, 200)
                    } catch (t: Throwable) {
                        -1
                    }
                    if (sent < 0) {
                        Log.w(TAG, "bulk write failed")
                    }
                } else {
                    try {
                        Thread.sleep(20)
                    } catch (_: InterruptedException) {
                        break
                    }
                }
            }
        }.apply { name = "tef-usb-tx"; start() }
        return true
    }

    fun stop() {
        running.set(false)
        try {
            reader?.join(500)
        } catch (_: InterruptedException) {
        }
        try {
            writer?.join(500)
        } catch (_: InterruptedException) {
        }
        reader = null
        writer = null
        try {
            val conn = connection
            if (conn != null) {
                if (controlClaimed) {
                    controlInterface?.let { conn.releaseInterface(it) }
                }
                dataInterface?.let { conn.releaseInterface(it) }
            }
        } catch (t: Throwable) {
            Log.w(TAG, "releaseInterface failed", t)
        }
        try {
            connection?.close()
        } catch (_: Throwable) {
        }
        connection = null
        dataInterface = null
        controlInterface = null
        controlClaimed = false
        inEndpoint = null
        outEndpoint = null
    }

    private fun configureCdcLine(conn: UsbDeviceConnection, interfaceIndex: Int) {
        // USB CDC ACM SET_LINE_CODING: 115200 baud, 1 stop bit, no parity, 8 data bits.
        val lineCoding = lineCoding115200()
        val requestType = UsbConstants.USB_DIR_OUT or
            UsbConstants.USB_TYPE_CLASS or
            USB_RECIP_INTERFACE
        val lineResult = try {
            conn.controlTransfer(
                requestType,
                CDC_SET_LINE_CODING,
                0,
                interfaceIndex,
                lineCoding,
                lineCoding.size,
                CONTROL_TIMEOUT_MS,
            )
        } catch (t: Throwable) {
            Log.w(TAG, "SET_LINE_CODING failed", t)
            -1
        }
        if (lineResult < 0) {
            Log.w(TAG, "SET_LINE_CODING rejected (iface=$interfaceIndex), continuing")
        }
        // Assert DTR + RTS so firmware CDC (TinyUSB) considers the port open.
        val stateResult = try {
            conn.controlTransfer(
                requestType,
                CDC_SET_CONTROL_LINE_STATE,
                CDC_CONTROL_DTR or CDC_CONTROL_RTS,
                interfaceIndex,
                null,
                0,
                CONTROL_TIMEOUT_MS,
            )
        } catch (t: Throwable) {
            Log.w(TAG, "SET_CONTROL_LINE_STATE failed", t)
            -1
        }
        if (stateResult < 0) {
            Log.w(TAG, "SET_CONTROL_LINE_STATE rejected (iface=$interfaceIndex), continuing")
        }
    }

    companion object {
        private const val TAG = "TefUsbSerial"
        const val TEF_VID = 0x1209
        const val TEF_PID = 0x6687
        private const val USB_RECIP_INTERFACE = 0x01
        private const val CDC_SET_LINE_CODING = 0x20
        private const val CDC_SET_CONTROL_LINE_STATE = 0x22
        private const val CDC_CONTROL_DTR = 0x01
        private const val CDC_CONTROL_RTS = 0x02
        private const val CONTROL_TIMEOUT_MS = 200

        // Exposed for host-side/unit checks of the CDC 115200 8N1 line coding payload.
        fun lineCoding115200(): ByteArray = byteArrayOf(
            0x00, 0xC2.toByte(), 0x01, 0x00,
            0x00,
            0x00,
            0x08,
        )

        fun findSupportedDevices(manager: UsbManager): List<UsbDevice> {
            return manager.deviceList.values.filter { d ->
                (d.vendorId == TEF_VID && d.productId == TEF_PID) ||
                    d.vendorId == TEF_VID
            }
        }
    }
}
