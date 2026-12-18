import zlib
def ck(s): return (zlib.crc32(s.lower().encode()) ^ 0xFFFFFFFF) & 0xFFFFFFFF
for n in ['player','currentSkaterProfileIndex','bike_manufacturer','team_manufacturer','BikeHonda','BikeYamaha','BikeSuzuki','BikeKawasaki','BikeKTM','BikeHusqvarna','BikeAdams','BikeGeneric','params','bike_id','name']:
    print(f'{n:28} {ck(n):08X}')
