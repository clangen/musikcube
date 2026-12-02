package io.casey.musikcube.remote.service.gapless.db;

import androidx.room.Dao;
import androidx.room.Insert;
import androidx.room.OnConflictStrategy;
import androidx.room.Query;

import java.util.List;
import org.jspecify.annotations.NonNull;

@Dao
public interface GaplessDao {
    @Insert(onConflict = OnConflictStrategy.REPLACE)
    void insert(GaplessTrack... track);

    @Query("UPDATE GaplessTrack " +
           "SET state=:state " +
           "WHERE url=:url ")
    void update(int state, String url);

    @Query("DELETE FROM GaplessTrack WHERE state=:state")
    void deleteByState(int state);

    @Query("DELETE FROM GaplessTrack WHERE url=:url")
    void deleteByUrl(String url);

    @Query("SELECT * FROM GaplessTrack WHERE state=:state")
    @NonNull List<@NonNull GaplessTrack> queryByState(int state);

    @Query("SELECT * FROM GaplessTrack WHERE url=:url")
    @NonNull List<@NonNull GaplessTrack> queryByUrl(String url);
}
