/* SPDX-License-Identifier: GPL-3.0-only
 * Data-only Ride station accessors, OpenRCT2 developers 2014-2026. */
#include "Ride.h"
namespace OpenRCT2
{
    RideStation& Ride::getStation(StationIndex stationIndex)
    {
        return stations[stationIndex.ToUnderlying()];
    }

    const RideStation& Ride::getStation(StationIndex stationIndex) const
    {
        return stations[stationIndex.ToUnderlying()];
    }

    // Not 0: a ride that has never counted its stations must not believe it has.
    uint32_t gRideStationLayoutVersion = 1;

    size_t Ride::countUsedStations() const
    {
        size_t count = stations.size();
        while (count > 0)
        {
            const auto& station = stations[count - 1];
            if (!station.start.isNull() || !station.entrance.isNull() || !station.exit.isNull())
                break;
            count--;
        }
        _usedStations = static_cast<uint16_t>(count);
        _usedStationsVersion = gRideStationLayoutVersion;
        return count;
    }

    std::span<RideStation> Ride::getStations()
    {
        return stations;
    }

    std::span<const RideStation> Ride::getStations() const
    {
        return stations;
    }
}
