package io.casey.musikcube.remote.ui.settings.model

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query

@Dao
interface ConnectionsDao {
    @Insert(onConflict = OnConflictStrategy.REPLACE)
    fun insert(vararg connections: Connection)

    @Insert(onConflict = OnConflictStrategy.IGNORE)
    fun insertNew(connection: Connection): Long

    @Query("""
        UPDATE Connection SET name = :newName WHERE name = :oldName
        AND NOT EXISTS (SELECT 1 FROM Connection WHERE name = :newName)
    """)
    fun renameIfAvailable(oldName: String, newName: String): Int

    @Query("SELECT * FROM Connection ORDER BY LOWER(name)")
    fun query(): List<Connection>

    @Query("SELECT * FROM Connection WHERE name = :name")
    fun query(name: String): Connection?

    @Query("DELETE FROM Connection WHERE name = :name")
    fun delete(name: String)
}
