package cn.tefconsole.app

import android.hardware.usb.UsbConstants
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbEndpoint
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
    private var connection: UsbDeviceConnection? = null
    private var inEndpoint: UsbEndpoint? = null
    private var outEndpoint: UsbEndpoint? = null
    private val running = AtomicBoolean(false)
    private var reader: Thread? = null
    private var writer: Thread? = null

    fun start(): Boolean {
        if (running.get()) return true
        val conn = manager.openDevice(device) ?: return false
        connection = conn

        var ifaceIndex = -1
        var inEp: UsbEndpoint? = null
        var outEp: UsbEndpoint? = null
        for (i in 0 until device.interfaceCount) {
            val iface = device.getInterface(i) ?: continue
            // Prefer CDC data interface (class 0x0A); fall back to any interface with bulk endpoints.
            for (e in 0 until iface.endpointCount) {
                val ep = iface.getEndpoint(e) ?: continue
                if (ep.type != UsbConstants.USB_ENDPOINT_XFER_BULK) continue
                if (ep.direction == UsbConstants.USB_DIR_IN && inEp == null) {
                    inEp = ep
                    ifaceIndex = i
                } else if (ep.direction == UsbConstants.USB_DIR_OUT && outEp == null) {
                    outEp = ep
                    if (ifaceIndex < 0) ifaceIndex = i
                }
            }
            if (iface.interfaceClass == UsbConstants.USB_CLASS_CDC_DATA && inEp != null && outEp != null) {
                ifaceIndex = i
                break
            }
        }
        if (inEp == null || outEp == null || ifaceIndex < 0) {
            Log.w(TAG, "no bulk CDC endpoints on ${device.deviceName}")
            conn.close()
            connection = null
            return false
        }
        if (!conn.claimInterface(device.getInterface(ifaceIndex), true)) {
            Log.w(TAG, "claimInterface failed")
            conn.close()
            connection = null
            return false
        }
        inEndpoint = inEp
        outEndpoint = outEp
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
            connection?.close()
        } catch (_: Throwable) {
        }
        connection = null
        inEndpoint = null
        outEndpoint = null
    }

    companion object {
        private const val TAG = "TefUsbSerial"
        const val TEF_VID = 0x1209
        const val TEF_PID = 0x6687

        fun findSupportedDevices(manager: UsbManager): List<UsbDevice> {
            return manager.deviceList.values.filter { d ->
                (d.vendorId == TEF_VID && d.productId == TEF_PID) ||
                    d.vendorId == TEF_VID
            }
        }
    }
}
