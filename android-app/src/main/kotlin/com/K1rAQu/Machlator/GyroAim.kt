package com.K1rAQu.Machlator

import android.app.Activity
import android.content.Context
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.os.Build
import android.view.InputDevice
import android.view.Surface
import java.util.Locale

/**
 * The phone's gyroscope for aiming (LiveSettings.gyroMode): how fast the phone turns, as the player sees it on the
 * screen, handed on to the on-screen controls (ControlsView.gyro), which turn it into mouse movement or the right
 * stick. The sensor is listened to only while the setting is on and the game is in front.
 *
 * The sensor reports rotation about the phone's own axes (x to the right of a phone held upright, y to its top, z
 * out of the screen). The game runs in landscape, either way round, so the axes are mapped by the display's rotation:
 * "look right" is the turn about the screen's vertical axis, "look up" the tilt of the screen's top towards the
 * player (the screen is a window: tilting its top towards oneself points it up).
 *
 * Device readings pass through [Tilt] (GyroTilt.kt).
 *
 * With a real controller it is that one's own gyroscope, when Android offers it (DualSense, DualShock 4, Switch Pro), and
 * the turn goes to its right stick ([toPad], GyroStick). A controller that is part of the device, as on a handheld console,
 * turns with the screen: there it is the device's. So does a telescopic controller clamped to the phone, or any other
 * controller Android reports without a gyroscope of its own: the device's gyroscope then turns its right stick.
 */
class GyroAim(
    private val activity: Activity,
    private val onTurn: (yawRight: Float, pitchUp: Float, dt: Float, toPad: Boolean) -> Unit,
) : SensorEventListener {
    private companion object {
        const val SONY = 0x054c
        const val NINTENDO = 0x057e
        /** 200 readings a second (us), the most an app gets without the HIGH_SAMPLING_RATE_SENSORS permission. */
        const val PERIOD_US = 5000
    }

    /** Reading source; [gravity] for device gyro. */
    private class Source(val manager: SensorManager, val sensor: Sensor, val controller: InputDevice?, val toPad: Boolean,
        val gravity: Sensor? = null)

    /** What each controller says while it lies still, by its id: kept while the game is out of sight. */
    private val rests = HashMap<Int, GyroRest>()

    /** Device gyro in player space. */
    private val tilt = Tilt()
    /** Smoothing time, seconds. */
    var smooth = 0.02f
        set(v) { field = v; tilt.smooth = v }

    private var source: Source? = null
    private var lastNs = 0L
    private var lastReport = ""

    /** Listens for the on-screen controls, or with [controllers] for the real ones that play; none of them turns: it stops. */
    fun start(controllers: List<InputDevice> = emptyList()) {
        val want = if (controllers.isEmpty()) ofDevice(false)
        else controllers.firstNotNullOfOrNull { ofController(it) } ?: ofDevice(true)
        val now = source
        if (want != null && now != null && want.toPad == now.toPad && want.controller?.id == now.controller?.id) return
        stop()
        if (controllers.isNotEmpty()) {
            report("Gyroscope aiming: " + when {
                want == null -> "no gyroscope in the connected controller or the device"
                want.controller == null ->
                    if (controllers.any { !it.isExternal }) "the device's own gyroscope, with its built-in controller"
                    else "the device's own gyroscope, with the connected controller"
                else -> "the gyroscope of '${want.controller.name}'"
            })
        }
        if (want == null) return
        lastNs = 0L
        tilt.smooth = smooth
        tilt.stop()
        // SENSOR_DELAY_GAME is 50 a second: fewer than the frames drawn, so the aim moved in steps.
        if (runCatching { want.manager.registerListener(this, want.sensor, PERIOD_US) }.getOrDefault(false)) {
            source = want
            // Up sensor.
            want.gravity?.let { runCatching { want.manager.registerListener(this, it, 20_000) } }
        }
    }

    fun stop() {
        val was = source ?: return
        source = null
        runCatching { was.manager.unregisterListener(this) }  // the controller may be gone
        tilt.stop()
        onTurn(0f, 0f, 0f, was.toPad)
    }

    private fun report(line: String) {
        if (line == lastReport) return
        lastReport = line
        MachlatorJni.nativeLogLine(line)
    }

    private fun ofDevice(toPad: Boolean): Source? {
        val m = activity.getSystemService(Context.SENSOR_SERVICE) as? SensorManager ?: return null
        val up = m.getDefaultSensor(Sensor.TYPE_GRAVITY) ?: m.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
        return m.getDefaultSensor(Sensor.TYPE_GYROSCOPE)?.let { Source(m, it, null, toPad, up) }
    }

    /** Android 12 can throw for controllers without sensors: there only those known to have them are asked. */
    private fun ofController(d: InputDevice): Source? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU && d.vendorId != SONY && d.vendorId != NINTENDO) return null
        return runCatching {
            val m = d.sensorManager
            m.getDefaultSensor(Sensor.TYPE_GYROSCOPE)?.let { Source(m, it, d, true) }
        }.getOrNull()
    }

    override fun onSensorChanged(e: SensorEvent) {
        val from = source ?: return
        if (e.values.size < 3) return
        val rotation = activity.display?.rotation ?: Surface.ROTATION_90
        if (e.sensor.type != Sensor.TYPE_GYROSCOPE) {
            // Up vector.
            if (from.controller == null) {
                val (sx, sy) = Tilt.turned(rotation, e.values[0], e.values[1])
                tilt.gravity(e.timestamp, sx, sy, e.values[2], e.sensor.type == Sensor.TYPE_ACCELEROMETER)
            }
            return
        }
        val dt = if (lastNs == 0L) 0f else ((e.timestamp - lastNs) / 1e9f).coerceIn(0f, 0.1f)
        lastNs = e.timestamp
        if (dt <= 0f) return
        val gx = e.values[0]
        val gy = e.values[1]
        if (from.controller != null) {
            val (yaw, pitch) = GyroStick.turnOf(from.controller.vendorId, gx, gy, e.values[2])
            val rest = rests.getOrPut(from.controller.id) { GyroRest() }
            if (rest.reading(yaw, pitch, dt)) {
                report(String.format(Locale.US, "Gyroscope aiming: the controller lies still and says %.3f to the right, %.3f up " +
                    "(rad/s): taken off from now on", rest.yaw, rest.pitch))
            }
            onTurn(yaw - rest.yaw, pitch - rest.pitch, dt, true)
            return
        }
        // Device axes to player space.
        val (sx, sy) = Tilt.turned(rotation, gx, gy)
        val d = tilt.turn(e.timestamp, sx, sy, e.values[2])
        onTurn(tilt.right, tilt.up, d, from.toPad)
    }

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}
}
