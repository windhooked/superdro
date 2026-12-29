package com.superdro.app

import com.superdro.app.serial.ConnectionState
import org.json.JSONObject
import org.json.JSONTokener
import org.junit.Assert.*
import org.junit.Test

class PageLinkTest {

    private val sent = mutableListOf<String>()
    private val link = PageLink { sent.add(it) }

    @Test
    fun `only the latest position goes out with a flush`() {
        link.onLine("""{"pos":{"x":1,"z":2}}""")
        link.onLine("""{"pos":{"x":3,"z":4}}""")
        assertTrue(sent.isEmpty())
        link.flush()
        link.flush()
        assertEquals(listOf("""{"pos":{"x":3,"z":4}}"""), sent)
    }

    @Test
    fun `answers to commands never wait and are never dropped`() {
        val answers = List(3) { """{"ack":"jog","ok":false,"err":"at travel limit $it"}""" }
        answers.forEach(link::onLine)
        assertEquals(answers, sent)
    }

    @Test
    fun `a lost connection drops the waiting position`() {
        link.onLine("""{"pos":{"x":1,"z":2}}""")
        link.onConnection(ConnectionState.ERROR)
        link.flush()
        assertEquals(1, sent.size)
        assertFalse(JSONObject(sent[0]).getBoolean("serial"))
        link.onConnection(ConnectionState.CONNECTED)
        assertTrue(JSONObject(sent[1]).getBoolean("serial"))
    }

    @Test
    fun `a line from the cable stays text in the page`() {
        val nasty = """{"pos":"\"); alert(1); (\"</script>"}""" + "\n'\\"
        val script = PageLink.script(nasty)
        val argument = script.substringAfter("fromMachine(").removeSuffix(")")
        assertEquals(nasty, JSONTokener(argument).nextValue())
    }

    @Test
    fun `old WebViews are recognised`() {
        assertTrue(PageLink.tooOld("83.0.4103.106"))
        assertFalse(PageLink.tooOld("111.0.5563.116"))
        assertFalse(PageLink.tooOld("131.0"))
        assertFalse(PageLink.tooOld(null))
    }
}
