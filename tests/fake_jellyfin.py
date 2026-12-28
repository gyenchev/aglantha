#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fake Jellyfin server for aglantha host tests.

Implements just enough of the public Jellyfin API to exercise authentication,
catalogue browsing, artwork and watched/favourite marks.  Never used against a
real server; test-only state lives in this process.
"""
import argparse
import base64
import io
import json
import os
import sys
import threading
import time
import urllib.parse
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# The host test harness points every process at its own data directory.
DATA_DIR = os.environ.get("AGLANTHA_DATA", "build/test-data")

POSTER = base64.b64decode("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")
POSTER2 = base64.b64decode("/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAYEBAUEBAYFBQUGBgYHCQ4JCQgICRINDQoOFRIWFhUSFBQXGiEcFxgfGRQUHScdHyIjJSUlFhwpLCgkKyEkJST/2wBDAQYGBgkICREJCREkGBQYJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCQkJCT/wAARCADAAIADASIAAhEBAxEB/8QAHwAAAQUBAQEBAQEAAAAAAAAAAAECAwQFBgcICQoL/8QAtRAAAgEDAwIEAwUFBAQAAAF9AQIDAAQRBRIhMUEGE1FhByJxFDKBkaEII0KxwRVS0fAkM2JyggkKFhcYGRolJicoKSo0NTY3ODk6Q0RFRkdISUpTVFVWV1hZWmNkZWZnaGlqc3R1dnd4eXqDhIWGh4iJipKTlJWWl5iZmqKjpKWmp6ipqrKztLW2t7i5usLDxMXGx8jJytLT1NXW19jZ2uHi4+Tl5ufo6erx8vP09fb3+Pn6/8QAHwEAAwEBAQEBAQEBAQAAAAAAAAECAwQFBgcICQoL/8QAtREAAgECBAQDBAcFBAQAAQJ3AAECAxEEBSExBhJBUQdhcRMiMoEIFEKRobHBCSMzUvAVYnLRChYkNOEl8RcYGRomJygpKjU2Nzg5OkNERUZHSElKU1RVVldYWVpjZGVmZ2hpanN0dXZ3eHl6goOEhYaHiImKkpOUlZaXmJmaoqOkpaanqKmqsrO0tba3uLm6wsPExcbHyMnK0tPU1dbX2Nna4uPk5ebn6Onq8vP09fb3+Pn6/9oADAMBAAIRAxEAPwDxqilor0OU5LCUUtFHKFhKKWijlCwlFLRRyhYSiloo5QsJRS0UcoWEopaKOULCUUtFHKFgr1nwN8Bv+E08LWWvf8JF9j+1eZ+4+xeZs2yMn3vMGc7c9O9eTV9OfBvxd4c0v4b6RaX+v6TaXMfn74Z7yNHXM8hGVJyMgg/jVVbpaGkUr6nNf8Mvf9Tb/wCU7/7bR/wy9/1Nv/lO/wDttes/8J94Q/6GrQf/AAYRf/FUf8J94Q/6GrQf/BhF/wDFVhzzL5YnhHjn4Df8IX4Wvde/4SL7Z9l8v9x9i8vfukVPveYcY3Z6dq8mr6c+Mni7w5qnw31e0sNf0m7uZPI2QwXkbu2J4ycKDk4AJ/CvmOt6V2tSJJJ6BRRRWvKTYKKKKOULBRRRRyhYKKKKOULBRRRRyhYX8KPwor6x+B3/ACS3RP8At4/9KJKqrL2avYtRufJ34UfhX3ZRXP8AWfIrkPhP8KPwr7soo+s+Qch8J/hR+FfdleT/ALSn/Ii2P/YUj/8ARUtVCvzSSsJxPmv8KPwoorq5SbB+FH4UUUcoWD8KPwooo5QsH4UfhRRRyhYX8K9C8K/G/wAR+ENAtdEsLLSZba137GnikLnc7OckOB1Y9q89r1jwP8B/+Ez8LWWu/wDCRfY/tXmfufsXmbNsjJ97zBnO3PTvTqqCXv7FpB/w0p4v/wCgdoX/AH5l/wDjtH/DSni//oHaF/35l/8Ajtb3/DL/AP1Nv/lO/wDttH/DL/8A1Nv/AJTv/ttYc2H/AKuPUwf+GlPF/wD0DtC/78y//HaP+GlPF/8A0DtC/wC/Mv8A8dre/wCGX/8Aqbf/ACnf/baP+GX/APqbf/Kd/wDbaObD/wBXDUwf+GlPF/8A0DtC/wC/Mv8A8drnvG/xc13x9pMWmanaabDDFOtwrW0bqxYKy4O5yMYY9vSu/wD+GX/+pt/8p3/22j/hl/8A6m3/AMp3/wBtoU8OndfqFmeE/hR+Fe7f8Mv/APU2/wDlO/8AttH/AAy//wBTb/5Tv/ttafWKXcVjwn8KPwru/ih8L/8AhW/9mf8AE3/tH7f5v/Lv5Xl7Nn+02c7/AG6VwlbQakuaIWD8KPwooquUVg/Cj8KKKOULC19NfBzxd4c0v4caRaX+v6TaXMfn74Z7yNHXM8hGVJyMgg/jXzLg0YNOtQVSPKyz7N/4T3wj/wBDToX/AIHxf/FUf8J74R/6GnQv/A+L/wCKr4ywaMGub+z49wPs3/hPfCP/AENOhf8AgfF/8VR/wnvhH/oadC/8D4v/AIqvjLBowaP7Pj3A+zf+E98I/wDQ06F/4Hxf/FUf8J74R/6GnQv/AAPi/wDiq+MsGjBo/s+PcD7N/wCE98I/9DToX/gfF/8AFUf8J74R/wChp0L/AMD4v/iq+MsGjBo/s+PcD2b9ozX9I1z/AIR7+ytVsNQ8n7T5n2W4SXZnysZ2k4zg/ka8ZowaMGuulS5IqKCwUUYNGDWnKFgoowaMGjlCwuK+r/gf/wAku0X/ALeP/R8lfKFeheFfjd4i8IaDa6JYWWky21tv2NPFIXO52c5IcDqx7VljKEqkFGPcZ9T182/tJ/8AI82P/YMj/wDRstH/AA0n4u/6B2hf9+Zf/jlcT438b6j491WLU9ThtIZooFt1W2VlUqGZsncxOcse/pXPhcHUp1OaWwHPYoxRRXp8owxRiiijlAMUYooo5QDFGKKKOUAxRiiijlAMUYooo5QCvWPA/wACP+Ez8L2Wu/8ACQ/Y/tXmfufsfmbNsjJ97zBnO3PTvXlFfTPwd8W+HdM+HOkWl9r+k2lzH5++Ge7jR1zNIRlScjIIP41jjp1KdNOnvcbOa/4Zg/6m3/ynf/baP+GYP+pt/wDKd/8Aba9X/wCE88Jf9DToX/gfF/8AFUf8J54S/wChp0L/AMD4v/iq8r61ivP7v+AK7PKP+GYP+pt/8p3/ANto/wCGYP8Aqbf/ACnf/ba9X/4Tzwl/0NOhf+B8X/xVH/CeeEv+hp0L/wAD4v8A4qj61ivP7v8AgBdnyh448L/8IZ4ovdC+1/bPsvl/vvL8vfujV/u5OMbsde1YVdp8Yr+z1P4javd2N1Bd20nkbJoJA6NiGMHDDg4II/CuMr3aN5U4uW9kUJRS0VpyhYSiloo5QsJRS0UcoWEopaKOULBRS0VvylWEopaKOULCUUtFHKFhKKWijlCwlFLRRyhYSiloo5QsJRS0UcoWEopaKOULB+FH4UtFbcpVhPwo/Cloo5QsJ+FH4UtFHKFhPwo/Cloo5QsJ+FH4UtFHKFhPwo/Cloo5QsJ+FH4UtFHKFhPwo/Cloo5QsFFH4UfhW/KVYKKPwo/CjlCwUUfhR+FHKFgoo/Cj8KOULBRR+FH4UcoWCij8KPwo5QsFFH4UfhRyhYKKPwo/CjlCwtFFUv7Zsf8Anv8A+ON/hTqVadO3tJJX7uxTsty7RVL+2bH/AJ7/APjjf4Uf2zY/89//ABxv8Kz+t4f/AJ+R+9C5o9y7RVL+2bH/AJ7/APjjf4Uf2zY/89//ABxv8KPreH/5+R+9BzR7l2iqX9s2P/Pf/wAcb/Cj+2bH/nv/AOON/hR9bw//AD8j96Dmj3LtFUv7Zsf+e/8A443+FH9s2P8Az3/8cb/Cj63h/wDn5H70HNHuXaKpf2zY/wDPf/xxv8KP7Zsf+e//AI43+FH1vD/8/I/eg5o9y7RVL+2bH/nv/wCON/hR/bNj/wA9/wDxxv8ACj63h/8An5H70HNHuXaKpf2zY/8APf8A8cb/AAq4jiRFdDlWAIPqK0p1qVR2pyT9Hcaaew6uLrtKh+w2v/PtB/3wK5M0yyWL5eWVrX/G3+Qpw5jkaK677Da/8+0H/fAo+w2v/PtB/wB8CvJ/1bq/zoz9i+5yNFdd9htf+faD/vgUfYbX/n2g/wC+BR/q3V/nQexfc5Giuu+w2v8Az7Qf98Cj7Da/8+0H/fAo/wBW6v8AOg9i+5yNFdd9htf+faD/AL4FH2G1/wCfaD/vgUf6t1f50HsX3ORorrvsNr/z7Qf98Cj7Da/8+0H/AHwKP9W6v86D2L7nI0V132G1/wCfaD/vgUfYbX/n2g/74FH+rdX+dB7F9zka66y/48rf/rmv8qPsNr/z7Qf98CplUKoVQAAMADtXqZZlU8JKUpSvcuFPlP/Z")
POSTER3 = base64.b64decode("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")
BACKDROP = base64.b64decode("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")

SERVER_NAME = "Test Jellyfin"
SERVER_VERSION = "10.9.9"
# Used by the bounded-download fallback when a server has no BitrateTest.
FALLBACK_BLOB = bytes(range(256)) * 4096  # 1 MiB
# A small but valid PBP for the GitHub update fixtures.  The magic and size
# are what the client validates before staging it for the self-commit.
UPDATE_PBP = b"\x00PBP" + b"AGLANTHA-TEST-EBOOT\n" + bytes(range(256)) * 6000
def make_update_zip(prefix=""):
    """Release layouts: current zips are rooted at the game folder (EBOOT.PBP
    and fonts/), older ones carry the PSP/GAME/AGLANTHA/ prefix."""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(prefix + "EBOOT.PBP", UPDATE_PBP)
        z.writestr(prefix + "fonts/Test.ttf", b"font data\n" * 100)
    return buf.getvalue()

UPDATE_ZIP = make_update_zip()
LEGACY_UPDATE_ZIP = make_update_zip("PSP/GAME/AGLANTHA/")
AUDIO = (b"ID3\x04\x00\x00\x00\x00\x00\x00" + b"\xff\xfb\x90\x64" +
         bytes(32768))

SUBTITLE = (b"1\n"
            b"00:00:01,000 --> 00:00:03,000\n"
            b"Hello from the server\n"
            b"\n"
            b"2\n"
            b"00:00:04,000 --> 00:00:06,500\n"
            b"Second line\n")

class State:
    def __init__(self):
        self.lock = threading.Lock()
        self.tokens = {}
        self.next_token = 1
        self.requests = 0
        self.connections = 0
        self.auths = 0
        self.auth_failures = 0
        self.marks = 0
        self.played = {"m2": True}
        self.favorites = {}
        self.resume = {"m1": 1800000000, "e1": 300000000}
        self.delay_ms = 0
        self.bw_delay_ms = 0
        self.update_delay_ms = 0
        self.bw_requests = 0
        self.bw_bytes = 0
        self.downloads = 0
        self.mode = "normal"
        self.playing = 0
        self.progress = 0
        self.stopped = 0
        self.last_playing = {}
        self.last_progress = {}
        self.last_stopped = {}
        self.playlists = {"pl1": ["t1", "t2"]}
        self.play_counts = {"t1": 12, "t4": 5}
        self.next_playlist = 2
        self.playback_info = 0
        self.segment_requests = 0
        self.trickplay_requests = 0
        self.report_issues = 0

STATE = State()

ITEMS = {
    "lib-movies": {"Name": "Movies", "Type": "CollectionFolder", "CollectionType": "movies",
                   "IsFolder": True, "ImageTags": {"Primary": "tag-lib-movies"}},
    "lib-shows": {"Name": "Shows", "Type": "CollectionFolder", "CollectionType": "tvshows",
                  "IsFolder": True, "ImageTags": {"Primary": "tag-lib-shows"}},
    "m1": {"Name": "The Quiet Harbour", "Type": "Movie", "MediaType": "Video",
           "ProductionYear": 2019, "RunTimeTicks": 67200000000, "OfficialRating": "PG-13",
           "CommunityRating": 7.8, "DateCreated": "2024-02-03T10:00:00.0000000Z",
           "Overview": "A lighthouse keeper finds a message in a bottle that changes the course of one long winter on the coast.",
           "ImageTags": {"Primary": "tag-m1"},
           "BackdropImageTags": ["bd-m1"], "ParentId": "lib-movies"},
    "m2": {"Name": "Night Train", "Type": "Movie", "MediaType": "Video",
           "ProductionYear": 2021, "RunTimeTicks": 59400000000, "OfficialRating": "R",
           "CommunityRating": 8.4, "DateCreated": "2024-06-11T10:00:00.0000000Z",
           "Overview": "Two strangers share the last carriage of a sleeper train and a secret they cannot leave behind.",
           "ImageTags": {"Primary": "tag-m2"},
           "BackdropImageTags": ["bd-m2"], "ParentId": "lib-movies"},
    "m3": {"Name": "Paper Moons", "Type": "Movie", "MediaType": "Video",
           "ProductionYear": 2016, "RunTimeTicks": 54000000000, "OfficialRating": "PG",
           "CommunityRating": 6.9, "DateCreated": "2023-01-05T10:00:00.0000000Z",
           "Overview": "A small-town cinema projects one last season of films before the projector goes dark.",
           "ImageTags": {"Primary": "tag-m3"},
           "BackdropImageTags": ["bd-m3"], "ParentId": "lib-movies"},
    "s1": {"Name": "Northern Lights", "Type": "Series",
           "ProductionYear": 2022, "CommunityRating": 8.1, "OfficialRating": "TV-14",
           "DateCreated": "2024-09-01T10:00:00.0000000Z",
           "DateLastMediaAdded": "2024-09-20T10:00:00.0000000Z",
           "Overview": "A meteorologist returns to her home island and finds the aurora hiding more than light.",
           "ImageTags": {"Primary": "tag-s1"},
           "BackdropImageTags": ["bd-s1"], "ParentId": "lib-shows"},
    "se1": {"Name": "Season 1", "Type": "Season", "SeriesId": "s1", "SeriesName": "Northern Lights",
            "ParentIndexNumber": 1, "IndexNumber": 1, "IsFolder": True,
            "ProductionYear": 2022, "DateCreated": "2024-09-01T10:00:00.0000000Z",
            "SeriesPrimaryImageTag": "tag-s1", "ParentId": "s1"},
    "e1": {"Name": "First Light", "Type": "Episode", "MediaType": "Video",
           "SeriesId": "s1", "SeasonId": "se1", "SeriesName": "Northern Lights",
           "ParentIndexNumber": 1, "IndexNumber": 1, "RunTimeTicks": 28200000000,
           "ProductionYear": 2022, "DateCreated": "2024-09-01T10:05:00.0000000Z",
           "Overview": "The first storm of the season brings a visitor who knows the island better than she does.",
           "SeriesPrimaryImageTag": "tag-s1", "ParentId": "se1",
           "ParentBackdropItemId": "s1", "ParentBackdropImageTags": ["bd-s1"]},
    "e2": {"Name": "Sister City", "Type": "Episode", "MediaType": "Video",
           "SeriesId": "s1", "SeasonId": "se1", "SeriesName": "Northern Lights",
           "ParentIndexNumber": 1, "IndexNumber": 2, "RunTimeTicks": 27600000000,
           "ProductionYear": 2022, "DateCreated": "2024-09-08T10:05:00.0000000Z",
           "Overview": "A sister city on the other side of the water reports the same lights, one night earlier.",
           "SeriesPrimaryImageTag": "tag-s1", "ParentId": "se1",
           "ParentBackdropItemId": "s1", "ParentBackdropImageTags": ["bd-s1"]},
    "e3": {"Name": "Red Sky in the Morning", "Type": "Episode", "MediaType": "Video",
           "SeriesId": "s1", "SeasonId": "se1", "SeriesName": "Northern Lights",
           "ParentIndexNumber": 1, "IndexNumber": 3, "RunTimeTicks": 28800000000,
           "ProductionYear": 2022, "DateCreated": "2024-09-15T10:05:00.0000000Z",
           "Overview": "An early red sky sends the whole island to the harbour, and the instruments to their limits.",
           "SeriesPrimaryImageTag": "tag-s1", "ParentId": "se1",
           "ParentBackdropItemId": "s1", "ParentBackdropImageTags": ["bd-s1"]},
    "lib-music": {"Name": "Music", "Type": "CollectionFolder", "CollectionType": "music",
                  "IsFolder": True, "ImageTags": {"Primary": "tag-lib-music"}},
    "ar1": {"Name": "Aurora Field", "Type": "MusicArtist", "IsFolder": True,
            "Overview": "Slow-burning ambient folk recorded on the north coast.",
            "ImageTags": {"Primary": "tag-ar1"},
            "BackdropImageTags": ["bd-ar1"], "ParentId": "lib-music",
            "AlbumArtistId": "ar1"},
    "ar2": {"Name": "The Long Way Home", "Type": "MusicArtist", "IsFolder": True,
            "Overview": "A two-piece band that writes songs about trains and weather.",
            "ImageTags": {"Primary": "tag-ar2"},
            "BackdropImageTags": ["bd-ar2"], "ParentId": "lib-music",
            "AlbumArtistId": "ar2"},
    "al1": {"Name": "Winter Signals", "Type": "MusicAlbum", "IsFolder": True,
            "AlbumArtist": "Aurora Field", "AlbumArtists": [{"Id": "ar1", "Name": "Aurora Field"}],
            "ProductionYear": 2023, "RunTimeTicks": 18300000000,
            "DateCreated": "2024-02-03T10:00:00.0000000Z",
            "Overview": "Nine quiet pieces for short days.",
            "ImageTags": {"Primary": "tag-al1"},
            "BackdropImageTags": ["bd-al1"], "ParentId": "lib-music",
            "AlbumArtistId": "ar1"},
    "al2": {"Name": "Paper Lanterns", "Type": "MusicAlbum", "IsFolder": True,
            "AlbumArtist": "The Long Way Home", "AlbumArtists": [{"Id": "ar2", "Name": "The Long Way Home"}],
            "ProductionYear": 2021, "RunTimeTicks": 14100000000,
            "DateCreated": "2023-03-03T10:00:00.0000000Z",
            "Overview": "Songs for the last train.",
            "ImageTags": {"Primary": "tag-al2"},
            "BackdropImageTags": ["bd-al2"], "ParentId": "lib-music",
            "AlbumArtistId": "ar2"},
    "t1": {"Name": "First Snow", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al1", "Album": "Winter Signals", "AlbumArtist": "Aurora Field",
           "AlbumArtists": [{"Id": "ar1", "Name": "Aurora Field"}],
           "Artists": ["Aurora Field"], "ParentIndexNumber": 1, "IndexNumber": 1,
           "RunTimeTicks": 2140000000, "ProductionYear": 2023,
           "DateCreated": "2024-02-03T10:01:00.0000000Z",
           "AlbumPrimaryImageTag": "tag-al1", "ParentId": "al1",
           "AlbumArtistId": "ar1"},
    "t2": {"Name": "Glass Harbour", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al1", "Album": "Winter Signals", "AlbumArtist": "Aurora Field",
           "AlbumArtists": [{"Id": "ar1", "Name": "Aurora Field"}],
           "Artists": ["Aurora Field"], "ParentIndexNumber": 1, "IndexNumber": 2,
           "RunTimeTicks": 2360000000, "ProductionYear": 2023,
           "DateCreated": "2024-02-03T10:02:00.0000000Z",
           "AlbumPrimaryImageTag": "tag-al1", "ParentId": "al1",
           "AlbumArtistId": "ar1"},
    "t3": {"Name": "Northbound", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al1", "Album": "Winter Signals", "AlbumArtist": "Aurora Field",
           "AlbumArtists": [{"Id": "ar1", "Name": "Aurora Field"}],
           "Artists": ["Aurora Field"], "ParentIndexNumber": 1, "IndexNumber": 3,
           "RunTimeTicks": 1980000000, "ProductionYear": 2023,
           "DateCreated": "2024-02-03T10:03:00.0000000Z",
           "AlbumPrimaryImageTag": "tag-al1", "ParentId": "al1",
           "AlbumArtistId": "ar1"},
    "t4": {"Name": "Last Train", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al2", "Album": "Paper Lanterns",
           "AlbumArtist": "The Long Way Home",
           "AlbumArtists": [{"Id": "ar2", "Name": "The Long Way Home"}],
           "Artists": ["The Long Way Home"], "ParentIndexNumber": 1, "IndexNumber": 1,
           "RunTimeTicks": 2210000000, "ProductionYear": 2021,
           "DateCreated": "2023-03-03T10:01:00.0000000Z",
           "AlbumPrimaryImageTag": "tag-al2", "ParentId": "al2",
           "AlbumArtistId": "ar2"},
    "t5": {"Name": "Lanterns", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al2", "Album": "Paper Lanterns",
           "AlbumArtist": "The Long Way Home",
           "AlbumArtists": [{"Id": "ar2", "Name": "The Long Way Home"}],
           "Artists": ["The Long Way Home"], "ParentIndexNumber": 1, "IndexNumber": 2,
           "RunTimeTicks": 2060000000, "ProductionYear": 2021,
           "DateCreated": "2023-03-03T10:02:00.0000000Z",
           "AlbumPrimaryImageTag": "tag-al2", "ParentId": "al2",
           "AlbumArtistId": "ar2"},
    "theme-aurora": {"Name": "Aurora Field Theme", "Type": "Audio", "MediaType": "Audio",
           "AlbumId": "al1", "Album": "Winter Signals", "AlbumArtist": "Aurora Field",
           "AlbumArtists": [{"Id": "ar1", "Name": "Aurora Field"}],
           "Artists": ["Aurora Field"], "ParentIndexNumber": 1, "IndexNumber": 9,
           "RunTimeTicks": 420000000, "ProductionYear": 2023,
           "AlbumPrimaryImageTag": "tag-al1", "ParentId": "al1",
           "AlbumArtistId": "ar1"},
    "pl1": {"Name": "Quiet Evenings", "Type": "Playlist", "IsFolder": True,
            "MediaType": "Audio", "ChildCount": 2,
            "ImageTags": {"Primary": "tag-pl1"}, "ParentId": "lib-music"},
}

MEDIA_SEGMENTS = {
    "m1": [
        {"ItemId": "m1", "Type": "Intro", "StartTicks": 600000000,
         "EndTicks": 900000000},
        {"ItemId": "m1", "Type": "Outro", "StartTicks": 61800000000,
         "EndTicks": 64800000000},
    ],
    "e1": [
        {"ItemId": "e1", "Type": "Intro", "StartTicks": 100000000,
         "EndTicks": 250000000},
        {"ItemId": "e1", "Type": "Outro", "StartTicks": 26400000000,
         "EndTicks": 28200000000},
    ],
}

CHILDREN = {
    "lib-movies": ["m1", "m2", "m3"],
    "lib-shows": ["s1"],
    "s1": ["se1"],
    "se1": ["e1", "e2", "e3"],
    "lib-music": ["ar1", "ar2", "al1", "al2"],
    "al1": ["t1", "t2", "t3"],
    "al2": ["t4", "t5"],
}

# Search-only catalogue entries.  They live in the existing libraries but are
# not part of CHILDREN, so the library-listing tests keep their small counts
# while global search has enough hits to show grouping and a second page.
_MOVIE_NIGHTS = [
    ("sm1", "Night Shift"), ("sm2", "Nightfall"), ("sm3", "The Night Garden"),
    ("sm4", "Nights in Blue"), ("sm5", "Night Runner"), ("sm6", "Night Bus"),
    ("sm7", "Night Song"), ("sm8", "Night Market"), ("sm9", "Night Passage"),
]
for _i, (_sid, _name) in enumerate(_MOVIE_NIGHTS, 1):
    ITEMS[_sid] = {
        "Name": _name, "Type": "Movie", "MediaType": "Video",
        "ProductionYear": 2010 + _i, "RunTimeTicks": 60000000000,
        "OfficialRating": "PG-13", "CommunityRating": 7.0,
        "DateCreated": "2025-01-%02dT10:00:00.0000000Z" % _i,
        "Overview": "A search fixture for the night query.",
        "ImageTags": {"Primary": "tag-" + _sid}, "ParentId": "lib-movies",
    }

for _sid, _name, _season in (("s2", "Night Watch", "se2"),
                             ("s3", "Nightfall", "se3"),
                             ("s4", "Night Court", "se4")):
    ITEMS[_sid] = {
        "Name": _name, "Type": "Series", "ProductionYear": 2023,
        "OfficialRating": "TV-14", "CommunityRating": 8.0,
        "DateCreated": "2025-02-01T10:00:00.0000000Z",
        "Overview": "A search fixture series.",
        "ImageTags": {"Primary": "tag-" + _sid},
        "BackdropImageTags": ["bd-" + _sid], "ParentId": "lib-shows",
    }
    ITEMS[_season] = {
        "Name": "Season 1", "Type": "Season", "SeriesId": _sid,
        "SeriesName": _name, "ParentIndexNumber": 1, "IndexNumber": 1,
        "IsFolder": True, "ProductionYear": 2023,
        "DateCreated": "2025-02-01T10:00:00.0000000Z",
        "SeriesPrimaryImageTag": "tag-" + _sid, "ParentId": _sid,
    }
    CHILDREN[_sid] = [_season]
    CHILDREN[_season] = []

_EPISODE_NIGHTS = [
    ("se2", "e4", "Night Moves", 1), ("se2", "e5", "Night Shift", 2),
    ("se2", "e6", "The Long Night", 3), ("se2", "e7", "Night Owls", 4),
    ("se3", "e8", "Nightfall", 1), ("se3", "e9", "Night Beat", 2),
    ("se4", "e10", "Night Watch", 1),
]
for _season, _eid, _name, _num in _EPISODE_NIGHTS:
    _series = {"se2": "s2", "se3": "s3", "se4": "s4"}[_season]
    ITEMS[_eid] = {
        "Name": _name, "Type": "Episode", "MediaType": "Video",
        "SeriesId": _series, "SeasonId": _season,
        "SeriesName": ITEMS[_series]["Name"], "ParentIndexNumber": 1,
        "IndexNumber": _num, "RunTimeTicks": 27000000000,
        "ProductionYear": 2023, "DateCreated": "2025-03-01T10:00:00.0000000Z",
        "Overview": "A search fixture episode.",
        "SeriesPrimaryImageTag": "tag-" + _series, "ParentId": _season,
    }
    CHILDREN[_season].append(_eid)

# A type the client does not support.  IncludeItemTypes keeps it out of
# search results, and the client must never draw an empty group for it.
ITEMS["audio-night"] = {
    "Name": "Night Drive", "Type": "Audio", "MediaType": "Audio",
    "ParentId": "lib-movies", "ImageTags": {"Primary": "tag-audio-night"},
}

def user_data(item_id):
    return {
        "Played": bool(STATE.played.get(item_id, False)),
        "IsFavorite": bool(STATE.favorites.get(item_id, False)),
        "PlaybackPositionTicks": int(STATE.resume.get(item_id, 0)),
        "PlayCount": int(STATE.play_counts.get(item_id, 0)),
    }

def item_json(item_id, detail=False):
    base = dict(ITEMS[item_id])
    base["Id"] = item_id
    base["UserData"] = user_data(item_id)
    base["MediaSources"] = []
    base["ImageTags"] = dict(base.get("ImageTags", {}))
    if item_id in STATE.playlists:
        base["ChildCount"] = len(STATE.playlists[item_id])
    if detail:
        streams = [
            {"Type": "Video", "Index": 0, "Codec": "h264", "Width": 1920, "Height": 1080},
            {"Type": "Audio", "Index": 1, "Codec": "aac", "Language": "eng",
             "DisplayTitle": "English AAC stereo", "Channels": 2, "IsDefault": True},
            {"Type": "Audio", "Index": 2, "Codec": "aac", "Language": "jpn",
             "DisplayTitle": "Japanese AAC stereo", "Channels": 2},
            {"Type": "Subtitle", "Index": 3, "Codec": "subrip", "Language": "eng",
             "DisplayTitle": "English (SRT)", "IsExternal": True},
            {"Type": "Subtitle", "Index": 4, "Codec": "pgssub", "Language": "eng",
             "DisplayTitle": "English (PGS)"},
        ]
        base["MediaSources"] = [{
            "Id": item_id, "Container": "mkv", "Bitrate": 8120000,
            "DefaultAudioStreamIndex": 2,
            "MediaStreams": streams,
        }]
        base["Container"] = "mkv"
        base["Chapters"] = [
            {"StartPositionTicks": 0, "Name": "Opening"},
            {"StartPositionTicks": 300 * 10000000, "Name": "The harbour"},
            {"StartPositionTicks": 900 * 10000000, "Name": "The message"},
            {"StartPositionTicks": 1500 * 10000000, "Name": "The storm"},
            {"StartPositionTicks": 2100 * 10000000, "Name": "Credits"},
        ]
    return base

def descendants(parent, seen=None):
    seen = seen or set()
    out = []
    for child in CHILDREN.get(parent, []):
        if child in seen:
            continue
        seen.add(child)
        out.append(child)
        out.extend(descendants(child, seen))
    return out

def query_result(items, start=0, limit=None):
    total = len(items)
    if limit is not None:
        items = items[start:start + limit]
    return {"Items": items, "TotalRecordCount": total, "StartIndex": start}

def parse_qs(path):
    if "?" not in path:
        return path, {}
    p, q = path.split("?", 1)
    return p, urllib.parse.parse_qs(q)

def github_releases(port):
    """A GitHub /releases fixture: stable, prerelease and draft entries plus
    releases without an EBOOT asset."""
    base = "http://127.0.0.1:%d" % port

    def release(tag, name, date, body, draft=False, prerelease=False,
                with_asset=True, legacy_zip=False):
        assets = []
        if with_asset:
            zip_name = "legacy-psp.zip" if legacy_zip else "aglantha-psp.zip"
            zip_data = LEGACY_UPDATE_ZIP if legacy_zip else UPDATE_ZIP
            assets = [
                {"name": "aglantha-psp.zip", "size": len(zip_data),
                 "browser_download_url": base + "/aglantha/" + zip_name},
                {"name": "EBOOT.PBP", "size": len(UPDATE_PBP),
                 "browser_download_url": base + "/aglantha/EBOOT.PBP"},
            ]
        return {
            "tag_name": tag, "name": name, "draft": draft,
            "prerelease": prerelease,
            "published_at": date + "T06:00:00Z",
            "body": body, "assets": assets,
        }

    return [
        release("v1.6.0-rc1", "Aglantha 1.6.0 RC1", "2026-01-05",
                "Release candidate that must not appear.",
                prerelease=True),
        release("v99.0.0", "Aglantha 99.0.0", "2026-01-02",
                "Fixed subtitle centring and poster-cache compaction.\n"
                "Poster preload is now bounded by the selected cache size.\n\n"
                "Adds the in-app software update with staged EBOOT install.\n\n"
                "Network lanes keep browsing and playback independent."),
        release("v1.4.1", "Aglantha 1.4.1", "2025-12-20",
                "Small playback and network fixes.", legacy_zip=True),
        release("v1.4.0", "Aglantha 1.4.0", "2025-12-10",
                "TLS transport for HTTPS endpoints."),
        release("v1.3.0", "Aglantha 1.3.0", "2025-11-28",
                "Global search and music browsing."),
        release("v1.2.0", "Aglantha 1.2.0", "2025-11-10",
                "Draft release that must not appear.", draft=True),
        release("v1.1.0", "Aglantha 1.1.0", "2025-10-01",
                "Release without an EBOOT asset.", with_asset=False),
    ]

class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    def setup(self):
        super().setup()
        with STATE.lock:
            STATE.connections += 1
    def log_message(self, fmt, *args):
        with open(os.path.join(DATA_DIR, "fake_requests.log"), "a") as f:
            f.write((fmt % args) + "\n")

    def send_json(self, obj, status=200, chunked=False):
        data = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        if chunked:
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            # Deliberately use several chunks: catches offset bugs in the client.
            for i in range(0, len(data), 97):
                part = data[i:i + 97]
                self.wfile.write(("%x\r\n" % len(part)).encode() + part + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
        else:
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    def send_bytes(self, data, ctype="image/jpeg", status=200):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            # The client only reads a prefix of the fallback asset.
            pass

    def send_update_asset(self):
        data = UPDATE_PBP
        self.send_response(200)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        with STATE.lock:
            delay = STATE.update_delay_ms
        try:
            for off in range(0, len(data), 8192):
                self.wfile.write(data[off:off + 8192])
                self.wfile.flush()
                if delay:
                    time.sleep(delay / 1000.0)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def send_empty(self, status=204):
        self.send_response(status)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def token_ok(self):
        import re
        auth = self.headers.get("Authorization", "")
        m = re.search(r'Token="([^"]+)"', auth)
        if m:
            with STATE.lock:
                return m.group(1) in STATE.tokens
        return False

    def require_auth(self):
        if self.token_ok():
            return True
        self.send_json({"error": "Unauthorized"}, 401)
        return False

    def authed_user(self):
        import re
        auth = self.headers.get("Authorization", "")
        m = re.search(r'Token="([^"]+)"', auth)
        if m:
            return STATE.tokens.get(m.group(1))
        return None

    def report_playback(self, kind, body):
        try:
            data = json.loads(body.decode() or "{}")
        except Exception:
            data = {}
        item_id = data.get("ItemId", "")
        position = int(data.get("PositionTicks") or 0)
        with STATE.lock:
            if kind == "start":
                STATE.playing += 1
                STATE.last_playing = data
            elif kind == "progress":
                STATE.progress += 1
                STATE.last_progress = data
            else:
                STATE.stopped += 1
                STATE.last_stopped = data
            runtime = ITEMS.get(item_id, {}).get("RunTimeTicks", 0)
            if kind == "stop" and runtime > 0 and position >= runtime * 9 // 10:
                STATE.played[item_id] = True
                STATE.resume[item_id] = 0
            elif kind in ("progress", "stop") and item_id:
                STATE.resume[item_id] = position
        self.send_empty(204)

    def do_GET(self):
        path, qs = parse_qs(self.path)
        with open(os.path.join(DATA_DIR, "fake_requests.log"), "a") as f:
            f.write("GET %s auth=%s\n" % (path, self.headers.get("Authorization", "")))
        with STATE.lock:
            if path not in ("/__stats", "/__delay", "/__shutdown"):
                STATE.requests += 1
            delay = STATE.delay_ms
        if delay and path not in ("/__stats", "/__delay", "/__shutdown"):
            time.sleep(delay / 1000.0)

        if path == "/System/Info/Public":
            if STATE.mode == "html":
                self.send_bytes(b"<html><body>Not Jellyfin</body></html>", "text/html", 200)
                return
            self.send_json({"ServerName": SERVER_NAME, "Version": SERVER_VERSION,
                            "ProductName": "Jellyfin Server", "Id": "test-server",
                            "StartupWizardCompleted": True})
            return
        if path == "/Users/Public":
            self.send_json([])
            return
        if path == "/__stats":
            with STATE.lock:
                self.send_json({"requests": STATE.requests,
                                "connections": STATE.connections,
                                "auths": STATE.auths,
                                "auth_failures": STATE.auth_failures,
                                "marks": STATE.marks,
                                "bw_requests": STATE.bw_requests,
                                "bw_bytes": STATE.bw_bytes,
                                "downloads": STATE.downloads,
                                "playing": STATE.playing,
                                "progress": STATE.progress,
                                "stopped": STATE.stopped,
                                "last_playing": STATE.last_playing,
                                "last_progress": STATE.last_progress,
                                "last_stopped": STATE.last_stopped,
                                "playback_info": STATE.playback_info,
                                "segment_requests": STATE.segment_requests,
                                "trickplay_requests": STATE.trickplay_requests,
                                "report_issues": STATE.report_issues,
                                "played": STATE.played, "favorites": STATE.favorites,
                                "resume": STATE.resume, "tokens": len(STATE.tokens)})
            return
        if path == "/__delay":
            ms = int(qs.get("ms", ["0"])[0])
            with STATE.lock:
                STATE.delay_ms = ms
            self.send_json({"delay_ms": ms})
            return
        if path == "/__chunked":
            self.send_json({"chunked": True, "items": [1, 2, 3]}, chunked=True)
            return
        if path == "/__conn_close":
            data = b'{"close": true}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(data)
            self.close_connection = True
            return
        if path == "/__drop_after":
            data = b'{"drop": true}'
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)
            self.wfile.flush()
            self.close_connection = True
            return
        if path == "/__redirect":
            self.send_response(302)
            self.send_header("Location", "/System/Info/Public")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if path == "/__redirect_external":
            self.send_response(302)
            self.send_header("Location", "http://localhost:%d/__redirect_target" %
                             self.server.server_port)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if path == "/__redirect_target":
            self.send_json({
                "authorization": self.headers.get("Authorization", ""),
                "cookie": self.headers.get("Cookie", ""),
                "x_test": self.headers.get("X-Test", ""),
            })
            return
        if path == "/__shutdown":
            self.send_json({"bye": True})
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return

        # --- GitHub releases fixtures (no Jellyfin auth) ---
        if path == "/api/github/releases":
            self.send_json(github_releases(self.server.server_port))
            return
        if path == "/api/github/rate-limited":
            self.send_json(
                {"message": "API rate limit exceeded for 127.0.0.1."}, 403)
            return
        if path == "/aglantha/EBOOT.PBP":
            self.send_update_asset()
            return
        if path == "/aglantha/aglantha-psp.zip":
            self.send_bytes(UPDATE_ZIP, "application/zip")
            return
        if path == "/aglantha/legacy-psp.zip":
            self.send_bytes(LEGACY_UPDATE_ZIP, "application/zip")
            return

        if not path.startswith("/Items/") or "/Images/" not in path:
            if not self.require_auth():
                return

        # images
        if "/Images/" in path:
            parts = path.split("/")
            try:
                idx = parts.index("Images")
                item_id = parts[idx - 1]
                kind = parts[idx + 1]
            except (ValueError, IndexError):
                self.send_json({"error": "bad image path"}, 404)
                return
            if item_id not in ITEMS:
                self.send_json({"error": "no item"}, 404)
                return
            if kind == "Backdrop":
                if "BackdropImageTags" not in ITEMS[item_id] and "ParentBackdropImageTags" not in ITEMS[item_id]:
                    self.send_json({"error": "no backdrop"}, 404)
                    return
                self.send_bytes(BACKDROP)
            else:
                if "ImageTags" not in ITEMS[item_id] and "SeriesPrimaryImageTag" not in ITEMS[item_id]:
                    self.send_json({"error": "no image"}, 404)
                    return
                h = abs(hash(item_id)) % 3
                self.send_bytes([POSTER, POSTER2, POSTER3][h])
            return

        uid = self.authed_user()
        if not uid:
            self.send_json({"error": "Unauthorized"}, 401)
            return

        if path == "/Playback/BitrateTest":
            if STATE.mode == "no-bitrate":
                self.send_json({"error": "no bitrate endpoint"}, 404)
                return
            if STATE.mode == "bitrate-error":
                self.send_json({"error": "transcoder busy"}, 500)
                return
            size = int(qs.get("Size", qs.get("size", ["102400"]))[0])
            size = max(1, min(size, 100_000_000))
            with STATE.lock:
                delay = STATE.bw_delay_ms
                STATE.bw_requests += 1
                STATE.bw_bytes += size
            if delay:
                time.sleep(delay / 1000.0)
            # Deterministic bytes so the client can verify the full body.
            data = (b"0123456789abcdef" * ((size + 15) // 16))[:size]
            self.send_bytes(data, "application/octet-stream")
            return

        if path.startswith("/Items/") and path.endswith("/Download"):
            item_id = path.split("/")[2]
            if item_id not in ITEMS:
                self.send_json({"error": "no item"}, 404)
                return
            with STATE.lock:
                STATE.downloads += 1
            self.send_bytes(FALLBACK_BLOB, "application/octet-stream")
            return

        if path == f"/Users/{uid}/Views":
            items = [item_json(x) for x in ("lib-movies", "lib-shows", "lib-music")]
            self.send_json(query_result(items))
            return
        if path == "/UserItems/Resume":
            items = [item_json(x) for x in ("m1", "e1")]
            self.send_json(query_result(items))
            return
        if path == "/Shows/NextUp":
            self.send_json(query_result([item_json("e2")]))
            return
        if path == "/Items/Latest":
            parent = qs.get("ParentId", [""])[0]
            by_parent = {
                "lib-movies": ("m2",),
                "lib-shows": ("s1", "e2", "e1"),
                "lib-music": ("al1",),
            }
            ids = by_parent.get(parent, ("m2", "e1", "e2", "s1"))
            self.send_json([item_json(x) for x in ids])
            return
        if path == f"/Users/{uid}/Items":
            parent = qs.get("ParentId", [""])[0]
            search = qs.get("SearchTerm", [""])[0].strip().lower()
            types = qs.get("IncludeItemTypes", [""])[0]
            artists = qs.get("ArtistIds", [""])[0]
            recursive = qs.get("Recursive", ["false"])[0] == "true"
            if parent == "slow-list":
                # Holds the API lane for 1.5 s so a test can prove another
                # lane still serves a request meanwhile.
                time.sleep(1.5)
                self.send_json(query_result([]))
                return
            if parent == "big-list":
                # A full 96-item page with long overviews: the decoded JSON DOM
                # needs more than the old 256 KB arena.
                start = int(qs.get("StartIndex", ["0"])[0])
                limit = int(qs.get("Limit", ["48"])[0])
                base = item_json("m1")
                items = []
                for n in range(96):
                    item = dict(base)
                    item["Id"] = "big-%03d" % n
                    item["Name"] = "Big %03d" % n
                    item["ParentId"] = "big-list"
                    item["Overview"] = "x" * 1600
                    items.append(item)
                self.send_json(query_result(items, start, limit))
                return
            if artists:
                ids = [i for i in ITEMS
                       if ITEMS[i].get("AlbumArtistId") == artists]
            elif types and "Playlist" in types:
                ids = list(STATE.playlists.keys())
            elif parent:
                if search:
                    ids = [i for i in ITEMS
                           if ITEMS[i].get("ParentId") == parent]
                elif recursive:
                    ids = []

                    def walk(pid):
                        for child in CHILDREN.get(pid, []):
                            ids.append(child)
                            walk(child)

                    walk(parent)
                else:
                    ids = list(CHILDREN.get(parent, []))
            elif search:
                # No ParentId: search across every library, as the real
                # /Users/{userId}/Items endpoint does.
                ids = list(ITEMS.keys())
            else:
                # No ParentId: every item, filtered by IncludeItemTypes.  The
                # poster preload pages through this view.
                ids = list(ITEMS.keys())
            if types:
                allowed = set(t.strip() for t in types.split(",") if t.strip())
                ids = [i for i in ids if ITEMS[i]["Type"] in allowed]
            if search:
                ids = [i for i in ids if search in ITEMS[i]["Name"].lower()]
            filters = qs.get("Filters", [""])[0]
            if filters == "IsUnplayed":
                ids = [i for i in ids if not STATE.played.get(i)]
            elif filters == "IsFavorite":
                ids = [i for i in ids if STATE.favorites.get(i)]
            sort = qs.get("SortBy", ["SortName"])[0]
            order = qs.get("SortOrder", ["Ascending"])[0]
            if sort in ("ParentIndexNumber,IndexNumber", "IndexNumber"):
                ids.sort(key=lambda i: (ITEMS[i].get("ParentIndexNumber", 0),
                                        ITEMS[i].get("IndexNumber", 0)),
                         reverse=(order == "Descending"))
            elif sort == "DateCreated":
                ids.sort(key=lambda i: ITEMS[i].get("DateCreated", ""), reverse=(order == "Descending"))
            elif sort == "CommunityRating":
                ids.sort(key=lambda i: ITEMS[i].get("CommunityRating", 0), reverse=(order == "Descending"))
            elif "PlayCount" in sort:
                ids.sort(key=lambda i: STATE.play_counts.get(i, 0), reverse=(order == "Descending"))
            elif "ProductionYear" in sort:
                ids.sort(key=lambda i: (ITEMS[i].get("ProductionYear", 0), ITEMS[i]["Name"].lower()),
                         reverse=(order == "Descending"))
            else:
                ids.sort(key=lambda i: ITEMS[i]["Name"].lower(), reverse=(order == "Descending"))
            start = int(qs.get("StartIndex", ["0"])[0])
            limit = int(qs.get("Limit", ["48"])[0])
            self.send_json(query_result([item_json(x) for x in ids], start, limit))
            return
        if path.startswith("/Playlists/") and path.endswith("/Items"):
            playlist_id = path.split("/")[2]
            if playlist_id not in STATE.playlists:
                self.send_json({"error": "no playlist"}, 404)
                return
            entries = []
            for n, item_id in enumerate(STATE.playlists[playlist_id]):
                node = item_json(item_id)
                node["PlaylistItemId"] = "entry-%s-%d" % (playlist_id, n)
                entries.append(node)
            self.send_json(query_result(entries))
            return
        if path.startswith("/Items/") and path.endswith("/InstantMix"):
            seed = path.split("/")[2]
            mix = ["t1", "t4", "t2", "t5", "t3"]
            if ITEMS.get(seed, {}).get("MediaType") == "Audio":
                mix = [seed] + [i for i in mix if i != seed]
            limit = int(qs.get("Limit", ["32"])[0])
            self.send_json(query_result([item_json(x) for x in mix[:limit]]))
            return
        if path.startswith("/Audio/") and path.endswith("/Lyrics"):
            self.send_json({"Lyrics": [
                {"Text": "The first snow on the harbour wall", "Start": 10000000},
                {"Text": "and the boats asleep below", "Start": 50000000},
                {"Text": "we kept the lantern burning", "Start": 90000000},
                {"Text": "for the ones still out in the snow", "Start": 130000000},
            ]})
            return
        if path.startswith("/Items/") and path.endswith("/ThemeMedia"):
            self.send_json({"ThemeSongs": [item_json("theme-aurora")],
                            "ThemeVideos": []})
            return
        if path.startswith("/Audio/") and ("/stream" in path):
            self.send_bytes(AUDIO, "audio/mpeg")
            return
        if path.startswith(f"/Users/{uid}/Items/"):
            item_id = path.split("/")[-1]
            if item_id not in ITEMS:
                self.send_json({"error": "no item"}, 404)
                return
            self.send_json(item_json(item_id, detail=True))
            return
        if path.startswith("/Videos/") and "/Subtitles/" in path and \
                path.endswith("/Stream.srt"):
            self.send_bytes(SUBTITLE, "application/x-subrip")
            return
        if path.startswith("/MediaSegments/"):
            item_id = path[len("/MediaSegments/"):]
            if item_id not in ITEMS:
                self.send_json({"error": "no item"}, 404)
                return
            with STATE.lock:
                STATE.segment_requests += 1
            self.send_json(query_result(MEDIA_SEGMENTS.get(item_id, [])))
            return
        if path.startswith("/Videos/") and "/Trickplay/" in path and \
                path.endswith(".jpg"):
            parts = path.split("/")
            try:
                idx = parts.index("Trickplay")
                item_id = parts[idx - 1]
                width = int(parts[idx + 1])
            except (ValueError, IndexError):
                self.send_json({"error": "bad trickplay path"}, 404)
                return
            if item_id not in ITEMS or width != 240:
                self.send_json({"error": "no trickplay"}, 404)
                return
            with STATE.lock:
                STATE.trickplay_requests += 1
            self.send_bytes(BACKDROP)
            return
        self.send_json({"error": "not found"}, 404)

    def do_POST(self):
        path, qs = parse_qs(self.path)
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length) if length else b""
        with STATE.lock:
            STATE.requests += 1
            delay = STATE.delay_ms
        if delay:
            time.sleep(delay / 1000.0)

        if path == "/Users/AuthenticateByName":
            try:
                data = json.loads(body.decode() or "{}")
            except Exception:
                data = {}
            user = data.get("Username", "")
            pw = data.get("Pw", "")
            with STATE.lock:
                if user == "admin" and pw == "secret":
                    tok = "tok%d" % STATE.next_token
                    STATE.next_token += 1
                    STATE.tokens[tok] = "user-1"
                    STATE.auths += 1
                    self.send_json({"AccessToken": tok, "ServerId": "test-server",
                                    "User": {"Id": "user-1", "Name": "admin"}})
                else:
                    STATE.auth_failures += 1
                    self.send_json({"error": "bad credentials"}, 401)
            return
        if path == "/api/github/issues":
            # The issue report endpoint: Bearer token, JSON title/body.
            if self.headers.get("Authorization", "") != "Bearer test-token":
                self.send_json({"message": "Bad credentials"}, 401)
                return
            try:
                data = json.loads(body.decode() or "{}")
            except Exception:
                data = {}
            title = data.get("title", "")
            text = data.get("body", "")
            if not title.startswith("Aglantha report: ") or not text:
                self.send_json({"message": "Validation Failed"}, 422)
                return
            with STATE.lock:
                STATE.report_issues += 1
                n = STATE.report_issues
            self.send_json({"number": n,
                            "html_url": "https://github.com/gyenchev/aglantha/"
                                        "issues/%d" % n}, 201)
            return
        if not self.require_auth():
            return
        uid = self.authed_user()
        if path == "/Sessions/Playing":
            self.report_playback("start", body)
            return
        if path == "/Sessions/Playing/Progress":
            self.report_playback("progress", body)
            return
        if path == "/Sessions/Playing/Stopped":
            self.report_playback("stop", body)
            return
        if path.startswith("/Items/") and path.endswith("/PlaybackInfo"):
            item_id = path[len("/Items/"):-len("/PlaybackInfo")]
            if ITEMS.get(item_id, {}).get("MediaType") == "Audio":
                self.send_json({
                    "PlaySessionId": "audio-session-1",
                    "MediaSources": [{
                        "Id": item_id,
                        "Name": "Audio",
                        "Container": "mp3",
                        "SupportsDirectPlay": True,
                        "SupportsTranscoding": True,
                        "TranscodingUrl": ("/Audio/%s/stream.mp3?AudioCodec=mp3"
                                           "&Static=false" % item_id),
                        "MediaStreams": [
                            {"Type": "Audio", "Index": 0, "Language": "eng",
                             "Codec": "mp3", "Channels": 2, "IsDefault": True},
                        ],
                    }],
                })
                return
            with STATE.lock:
                STATE.playback_info += 1
            self.send_json({
                "PlaySessionId": "session-1",
                "MediaSources": [{
                    "Id": item_id,
                    "Name": "Test",
                    "Container": "mkv",
                    "Bitrate": 8120000,
                    "SupportsDirectPlay": False,
                    "SupportsTranscoding": True,
                    "TranscodingReasons": ["VideoCodecNotSupported",
                                           "AudioCodecNotSupported"],
                    "TranscodingUrl": ("/videos/%s/stream.mp4?VideoCodec=h264"
                                       "&AudioCodec=aac&VideoBitrate=1200000"
                                       % item_id),
                    "Trickplay": {
                        "240": {"Width": 240, "Height": 128,
                                "TileWidth": 2, "TileHeight": 2,
                                "ThumbnailCount": 48, "Interval": 10000,
                                "Bandwidth": 20000},
                    },
                    "MediaStreams": [
                        {"Type": "Video", "Index": 0, "Width": 1920,
                         "Height": 1080, "Codec": "hevc", "Profile": "Main 10",
                         "BitRate": 7800000},
                        {"Type": "Audio", "Index": 1, "Language": "eng",
                         "Codec": "aac", "Channels": 2, "IsDefault": True,
                         "BitRate": 192000, "SampleRate": 48000},
                        {"Type": "Subtitle", "Index": 2, "Language": "eng",
                         "Codec": "subrip", "DisplayTitle": "English"},
                    ],
                }],
            })
            return
        if path == "/Playlists":
            try:
                data = json.loads(body.decode() or "{}")
            except Exception:
                data = {}
            name = data.get("Name", "Playlist")
            with STATE.lock:
                pid = "pl%d" % STATE.next_playlist
                STATE.next_playlist += 1
                STATE.playlists[pid] = list(data.get("Ids", []))
            ITEMS[pid] = {"Name": name, "Type": "Playlist", "IsFolder": True,
                          "MediaType": "Audio", "ParentId": "lib-music",
                          "ImageTags": {"Primary": "tag-pl1"}}
            self.send_json({"Id": pid, "Name": name})
            return
        if path.startswith("/Playlists/") and path.endswith("/Items"):
            playlist_id = path.split("/")[2]
            ids = qs.get("Ids", [""])[0]
            with STATE.lock:
                for item_id in [x for x in ids.split(",") if x]:
                    STATE.playlists.setdefault(playlist_id, []).append(item_id)
            self.send_empty(204)
            return
        if path.startswith("/Playlists/") and path.count("/") == 2:
            playlist_id = path.split("/")[2]
            try:
                data = json.loads(body.decode() or "{}")
            except Exception:
                data = {}
            if playlist_id in ITEMS and data.get("Name"):
                ITEMS[playlist_id]["Name"] = data["Name"]
            self.send_empty(204)
            return
        parts = path.strip("/").split("/")
        if len(parts) == 4 and parts[2] in ("PlayedItems", "FavoriteItems"):
            item_id = parts[3]
            if item_id not in ITEMS:
                self.send_json({"error": "no item"}, 404)
                return
            favorite = parts[2] == "FavoriteItems"
            with STATE.lock:
                STATE.marks += 1
                if favorite:
                    STATE.favorites[item_id] = True
                else:
                    STATE.played[item_id] = True
                    STATE.resume[item_id] = 0
            self.send_json(user_data(item_id))
            return
        if path == "/__reset":
            with STATE.lock:
                STATE.played = {"m2": True}
                STATE.favorites = {}
                STATE.resume = {"m1": 1800000000, "e1": 300000000}
                STATE.marks = 0
                STATE.auths = 0
                STATE.playlists = {"pl1": ["t1", "t2"]}
                STATE.play_counts = {"t1": 12, "t4": 5}
            self.send_json({"ok": True})
            return
        self.send_json({"error": "not found"}, 404)

    def do_DELETE(self):
        path, qs = parse_qs(self.path)
        with STATE.lock:
            STATE.requests += 1
        if not self.require_auth():
            return
        uid = self.authed_user()
        if path.startswith("/Playlists/") and path.endswith("/Items"):
            playlist_id = path.split("/")[2]
            entries = qs.get("EntryIds", [""])[0].split(",")
            with STATE.lock:
                lst = STATE.playlists.get(playlist_id, [])
                for entry in entries:
                    if entry.startswith("entry-%s-" % playlist_id):
                        try:
                            n = int(entry.rsplit("-", 1)[1])
                        except ValueError:
                            continue
                        if 0 <= n < len(lst):
                            lst.pop(n)
            self.send_empty(204)
            return
        if path.startswith("/Playlists/") and path.count("/") == 2:
            playlist_id = path.split("/")[2]
            with STATE.lock:
                STATE.playlists.pop(playlist_id, None)
            self.send_empty(204)
            return
        parts = path.strip("/").split("/")
        if len(parts) == 4 and parts[2] in ("PlayedItems", "FavoriteItems"):
            item_id = parts[3]
            favorite = parts[2] == "FavoriteItems"
            with STATE.lock:
                STATE.marks += 1
                if favorite:
                    STATE.favorites[item_id] = False
                else:
                    STATE.played[item_id] = False
            self.send_json(user_data(item_id))
            return
        self.send_json({"error": "not found"}, 404)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=18096)
    ap.add_argument("--mode", default="normal")
    ap.add_argument("--bw-delay-ms", type=int, default=0,
                    help="delay each BitrateTest response (UI screenshots)")
    ap.add_argument("--update-delay-ms", type=int, default=0,
                    help="delay each 8 KB update asset chunk (UI screenshots)")
    args = ap.parse_args()
    os.makedirs(DATA_DIR, exist_ok=True)
    STATE.mode = args.mode
    STATE.bw_delay_ms = max(0, args.bw_delay_ms)
    STATE.update_delay_ms = max(0, args.update_delay_ms)
    ThreadingHTTPServer.allow_reuse_address = True
    srv = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    print("fake jellyfin on %d (%s)" % (args.port, args.mode), flush=True)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass

if __name__ == "__main__":
    main()
