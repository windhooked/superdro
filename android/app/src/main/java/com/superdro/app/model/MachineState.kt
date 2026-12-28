package com.superdro.app.model

data class MachineState(
    val xPosMm: Float = 0f,
    val zPosMm: Float = 0f,
    val rpm: Float = 0f,
    val state: String = "idle",
    val feedHold: Boolean = false,
    val estop: Boolean = false,
    val fault: String = "none",
    val xHomed: Boolean = false,   // travel limits are only active once homed
    val zHomed: Boolean = false
)

/** Operator message for the current alarm, or null when there is none. */
fun MachineState.alarmMessage(): String? = when {
    estop -> "E-STOP: release the button, then reset"
    state != "alarm" -> null
    fault != "none" -> "ALARM: ${fault.replace('_', ' ').uppercase()}"
    else -> "ALARM"
}

data class ToolOffset(
    val toolNumber: Int,
    val xOffset: Float = 0f,
    val zOffset: Float = 0f
)

enum class UnitMode { METRIC, IMPERIAL }
enum class XDisplayMode { DIAMETER, RADIUS }
