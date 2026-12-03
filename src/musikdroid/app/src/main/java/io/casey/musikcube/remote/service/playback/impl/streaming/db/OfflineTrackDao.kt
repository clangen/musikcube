package io.casey.musikcube.remote.service.playback.impl.streaming.db

import androidx.room.Dao
import androidx.room.Insert
import androidx.room.OnConflictStrategy
import androidx.room.Query

private const val trackOrder = " ORDER BY albumArtist, album, trackNum, title, externalId"
private const val trackPage = " LIMIT :limit OFFSET :offset"
private const val trackFilter = """
    WHERE title LIKE '%' || LOWER(:filter) || '%'
       OR album LIKE '%' || LOWER(:filter) || '%'
       OR albumArtist LIKE '%' || LOWER(:filter) || '%'
       OR artist LIKE '%' || LOWER(:filter) || '%'
"""

@Dao
interface OfflineTrackDao {
    @Insert(onConflict = OnConflictStrategy.REPLACE)
    fun insertTrack(vararg track: OfflineTrack)

    @Query("SELECT * FROM OfflineTrack" + trackOrder + trackPage)
    fun queryTracks(limit: Int, offset: Int): List<OfflineTrack>

    @Query("SELECT * FROM OfflineTrack" + trackFilter + trackOrder + trackPage)
    fun queryTracks(filter: String, limit: Int, offset: Int): List<OfflineTrack>

    @Query("SELECT * FROM OfflineTrack" + trackOrder)
    fun queryTracks(): List<OfflineTrack>

    @Query("SELECT * FROM OfflineTrack" + trackFilter + trackOrder)
    fun queryTracks(filter: String): List<OfflineTrack>

    @Query("SELECT COUNT(*) FROM OfflineTrack")
    fun countTracks(): Int

    @Query("SELECT COUNT(*) FROM OfflineTrack" + trackFilter)
    fun countTracks(filter: String): Int

    @Query("SELECT externalId, uri, title, artist, album, albumArtist, genre FROM OfflineTrack" + trackOrder)
    fun browseIndex(): android.database.Cursor

    @Query("SELECT * FROM OfflineTrack WHERE externalId IN (:ids)")
    fun tracksById(ids: List<String>): List<OfflineTrack>

    @Query("SELECT DISTINCT uri FROM OfflineTrack")
    fun queryUris(): List<String>

    @Query("DELETE FROM OfflineTrack WHERE uri IN (:uris)")
    fun deleteByUri(uris: List<String>)
}
