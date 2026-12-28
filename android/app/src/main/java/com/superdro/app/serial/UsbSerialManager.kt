package com.superdro.app.serial

import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.hardware.usb.UsbDevice
import android.hardware.usb.UsbDeviceConnection
import android.hardware.usb.UsbManager
import androidx.core.content.ContextCompat
import com.hoho.android.usbserial.driver.CdcAcmSerialDriver
import com.hoho.android.usbserial.driver.UsbSerialPort
import com.hoho.android.usbserial.driver.UsbSerialProber
import com.hoho.android.usbserial.util.SerialInputOutputManager
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.io.IOException

enum class ConnectionState {
    DISCONNECTED, CONNECTING, CONNECTED, ERROR
}

class UsbSerialManager(private val context: Context) {

    companion object {
        private const val ACTION_USB_PERMISSION = "com.superdro.app.USB_PERMISSION"
        private const val BAUD_RATE = 115200
    }

    private val usbManager = context.getSystemService(Context.USB_SERVICE) as UsbManager
    @Volatile private var serialPort: UsbSerialPort? = null
    private var connection: UsbDeviceConnection? = null
    @Volatile private var ioManager: SerialInputOutputManager? = null

    private var permissionPending = false
    private var permissionDenied = false

    private val _connectionState = MutableStateFlow(ConnectionState.DISCONNECTED)
    val connectionState: StateFlow<ConnectionState> = _connectionState.asStateFlow()

    var onDataReceived: ((String) -> Unit)? = null

    private val lineBuffer = StringBuilder()

    private val usbReceiver = object : BroadcastReceiver() {
        override fun onReceive(ctx: Context, intent: Intent) {
            when (intent.action) {
                ACTION_USB_PERMISSION -> onPermissionResult()
                UsbManager.ACTION_USB_DEVICE_DETACHED -> onDeviceDetached()
            }
        }
    }

    fun register() {
        val filter = IntentFilter().apply {
            addAction(ACTION_USB_PERMISSION)
            addAction(UsbManager.ACTION_USB_DEVICE_DETACHED)
        }
        ContextCompat.registerReceiver(
            context, usbReceiver, filter, ContextCompat.RECEIVER_NOT_EXPORTED
        )
    }

    fun unregister() {
        disconnect()
        try {
            context.unregisterReceiver(usbReceiver)
        } catch (_: Exception) {}
    }

    /**
     * Open the controller's serial port.
     *
     * Automatic calls (app start, resume, cable plugged in) leave a working
     * connection alone and do not repeat a permission request that is still open
     * or was denied. A user-initiated call starts over.
     */
    @Synchronized
    fun connect(userInitiated: Boolean) {
        if (userInitiated) {
            permissionPending = false
            permissionDenied = false
            closePort()
        } else if (serialPort != null) {
            return
        }

        val device = findDevice()
        if (device == null) {
            _connectionState.value = ConnectionState.ERROR
            return
        }

        if (usbManager.hasPermission(device)) {
            openDevice(device)
            return
        }
        if (permissionPending || permissionDenied) return

        permissionPending = true
        _connectionState.value = ConnectionState.CONNECTING
        val intent = PendingIntent.getBroadcast(
            context, 0,
            Intent(ACTION_USB_PERMISSION).setPackage(context.packageName),
            PendingIntent.FLAG_IMMUTABLE
        )
        usbManager.requestPermission(device, intent)
    }

    private fun findDevice(): UsbDevice? =
        UsbSerialProber.getDefaultProber().findAllDrivers(usbManager).firstOrNull()?.device

    // The result extras are not added to an immutable PendingIntent, so ask the
    // USB service instead.
    @Synchronized
    private fun onPermissionResult() {
        permissionPending = false
        if (serialPort != null) return
        val device = findDevice()
        if (device != null && usbManager.hasPermission(device)) {
            openDevice(device)
        } else {
            permissionDenied = device != null
            _connectionState.value = ConnectionState.ERROR
        }
    }

    @Synchronized
    private fun onDeviceDetached() {
        if (findDevice() != null) return   // something else was unplugged
        permissionPending = false
        permissionDenied = false
        disconnect()
    }

    private fun openDevice(device: UsbDevice) {
        try {
            val conn = usbManager.openDevice(device) ?: run {
                _connectionState.value = ConnectionState.ERROR
                return
            }
            connection = conn

            val port = CdcAcmSerialDriver(device).ports[0]
            port.open(conn)
            serialPort = port
            port.setParameters(BAUD_RATE, 8, UsbSerialPort.STOPBITS_1, UsbSerialPort.PARITY_NONE)

            lineBuffer.setLength(0)
            val io = SerialInputOutputManager(port)
            io.listener = object : SerialInputOutputManager.Listener {
                override fun onNewData(data: ByteArray) {
                    if (ioManager === io) processIncomingData(String(data))
                }
                override fun onRunError(e: Exception) = onReadError(io)
            }
            ioManager = io
            Thread(io).start()

            // The Pico only sends and receives while the host asserts DTR
            port.dtr = true

            _connectionState.value = ConnectionState.CONNECTED
        } catch (_: IOException) {
            closePort()
            _connectionState.value = ConnectionState.ERROR
        }
    }

    // Also called after a port is closed on purpose; that must not take down
    // the connection that replaced it.
    @Synchronized
    private fun onReadError(io: SerialInputOutputManager) {
        if (ioManager !== io) return
        closePort()
        _connectionState.value = ConnectionState.ERROR
    }

    private fun processIncomingData(data: String) {
        lineBuffer.append(data)
        var newlineIdx = lineBuffer.indexOf('\n')
        while (newlineIdx >= 0) {
            val line = lineBuffer.substring(0, newlineIdx).trim()
            if (line.isNotEmpty()) {
                onDataReceived?.invoke(line)
            }
            lineBuffer.delete(0, newlineIdx + 1)
            newlineIdx = lineBuffer.indexOf('\n')
        }
    }

    fun send(json: String) {
        try {
            serialPort?.write("$json\n".toByteArray(), 100)
        } catch (_: IOException) {}
    }

    @Synchronized
    fun disconnect() {
        closePort()
        _connectionState.value = ConnectionState.DISCONNECTED
    }

    private fun closePort() {
        val io = ioManager
        ioManager = null
        io?.stop()
        try { serialPort?.dtr = false } catch (_: Exception) {}
        try { serialPort?.close() } catch (_: Exception) {}
        serialPort = null
        try { connection?.close() } catch (_: Exception) {}
        connection = null
    }
}
