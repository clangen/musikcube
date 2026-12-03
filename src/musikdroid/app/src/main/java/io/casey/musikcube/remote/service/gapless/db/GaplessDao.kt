package io.casey.musikcube.remote.service.gapless.db

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query

@Dao
interface GaplessDao {
    @Insert(onConflict = OnConflictStrategy.REPLACE)
    fun insert(vararg track: GaplessTrack)

    @Query("UPDATE GaplessTrack SET state = :state WHERE url = :url")
    fun update(state: Int, url: String)

    @Query("DELETE FROM GaplessTrack WHERE state = :state")
    fun deleteByState(state: Int)

    @Query("DELETE FROM GaplessTrack WHERE url = :url")
    fun deleteByUrl(url: String)

    @Query("SELECT * FROM GaplessTrack WHERE state = :state")
    fun queryByState(state: Int): List<GaplessTrack>

    @Query("SELECT * FROM GaplessTrack WHERE url = :url")
    fun queryByUrl(url: String): List<GaplessTrack>
}
