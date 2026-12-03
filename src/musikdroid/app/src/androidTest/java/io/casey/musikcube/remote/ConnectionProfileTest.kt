package io.casey.musikcube.remote

import androidx.test.platform.app.InstrumentationRegistry
import io.casey.musikcube.remote.ui.settings.ConnectionEditor
import io.casey.musikcube.remote.ui.settings.model.Connection
import org.junit.Assert.*
import org.junit.Test
import java.util.UUID

class ConnectionProfileTest {
    @Test fun savedCertificateChoiceBelongsToTheProfileHost() {
        val instrumentation = InstrumentationRegistry.getInstrumentation()
        val dao = Application.appComponent.connectionsDb().connectionsDao()
        val name = UUID.randomUUID().toString()
        val other = UUID.randomUUID().toString()
        try {
            val profile = Connection().apply {
                this.name = name
                hostname = "studio.example"
                wssPort = 7905
                httpPort = 7906
                ssl = true
                noValidate = true
            }
            assertTrue(dao.insertNew(profile) != -1L)
            assertEquals(-1L, dao.insertNew(profile))
            dao.insert(Connection().apply { this.name = other })
            assertEquals(0, dao.renameIfAvailable(name, other))
            val current = dao.query(name)!!
            instrumentation.runOnMainSync {
                val editor = ConnectionEditor()
                editor.select(current)
                assertFalse(editor.validateCertificate)
                editor.changeHost("home.example")
                assertTrue(editor.validateCertificate)
            }
            dao.delete(other)
            assertEquals(1, dao.renameIfAvailable(name, other))
            assertEquals("studio.example", dao.query(other)!!.hostname)
            assertTrue(dao.query(other)!!.noValidate)
        } finally {
            dao.delete(name)
            dao.delete(other)
        }
    }
}
