package com.superdro.app.serial

import com.superdro.app.model.MachineState
import org.json.JSONObject

object Protocol {

    fun parseStatus(json: String): MachineState? {
        return try {
            val obj = JSONObject(json)

            // Skip ACK messages
            if (obj.has("ack")) return null

            val pos = obj.getJSONObject("pos")
            MachineState(
                xPosMm = pos.getDouble("x").toFloat(),
                zPosMm = pos.getDouble("z").toFloat(),
                rpm = obj.getDouble("rpm").toFloat(),
                state = obj.optString("state", "idle"),
                feedHold = obj.optBoolean("fh", false),
                estop = obj.optBoolean("estop", false),
                fault = obj.optString("els_fault", "none"),
                xHomed = obj.has("x_mach") && !obj.isNull("x_mach"),
                zHomed = obj.has("z_mach") && !obj.isNull("z_mach")
            )
        } catch (_: Exception) {
            null
        }
    }

    fun zeroCommand(axis: String): String =
        """{"cmd":"zero","axis":"$axis"}"""

    fun presetCommand(axis: String, value: Float): String =
        """{"cmd":"preset","axis":"$axis","value":$value}"""

    /** Make the current position machine zero, which the travel limits are measured from. */
    fun setHomeCommand(axis: String): String =
        """{"cmd":"set_home","axis":"$axis","pos":0}"""

    fun resetFaultCommand(): String =
        """{"cmd":"reset_fault"}"""

    fun configGetCommand(key: String): String =
        """{"cmd":"config_get","key":"$key"}"""

    fun configSetCommand(key: String, value: String): String =
        """{"cmd":"config_set","key":"$key","value":$value}"""

    fun configSaveCommand(): String =
        """{"cmd":"config_save"}"""

    fun configListCommand(): String =
        """{"cmd":"config_list"}"""
}
