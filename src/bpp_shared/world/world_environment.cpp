/*
 * Copyright (c) 2026, Aidan <JcbbcEnjoyer>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// WorldManager: time of day, weather queries and biome/climate lookups.

#include "world.h"
#include <cmath>
#include <span>

float WorldManager::GetCelestialAngle() const {
	int normalizedTime = int(elapsedTicks % DAY_LENGTH);

	// Subtract 1/4 of a day so sunrise = 0
	float timePercent = (float(normalizedTime) + 1.0f) / float(DAY_LENGTH) - 0.25f;
	if (timePercent < 0.0f)
		timePercent++;
	if (timePercent > 1.0f)
		timePercent--;

	// Merge linear time with cosine time
	float linearAngle = timePercent;
	timePercent = 1.0f - (std::cos(timePercent * JavaMath::PI) + 1.0f) / 2.0f;
	timePercent = linearAngle + (timePercent - linearAngle) / 3.0f;
	return timePercent;
}

void WorldManager::UpdateSkylightOffset() {
	float celestialAngle = GetCelestialAngle();
	float transformedAngle = 1.0f - (std::cos(celestialAngle * JavaMath::PI * 2.0f) * 2.0f + 0.5f);
	if (transformedAngle < 0.0f)
		transformedAngle = 0.0f;
	if (transformedAngle > 1.0f)
		transformedAngle = 1.0f;

	// Rain and thunder darken the sky
	const float rainStrength = weatherSystem ? weatherSystem->rainStrength : 0.0f;
	const float thunderStrength = weatherSystem ? weatherSystem->thunderStrength : 0.0f;

	transformedAngle = 1.0f - transformedAngle;
	transformedAngle = float(double(transformedAngle) * (1.0 - double(rainStrength * 5.0f) / 16.0));
	transformedAngle = float(double(transformedAngle) * (1.0 - double(thunderStrength * rainStrength * 5.0f) / 16.0));
	transformedAngle = 1.0f - transformedAngle;

	skylightOffset = int(transformedAngle * 11.0f);
}

bool WorldManager::CanRainHitSpot(Int3 _pos) {
	if (!weatherSystem || !weatherSystem->IsRaining())
		return false;
	if (!CanBlockSeeSky(_pos))
		return false;
	if (FindTopSolidBlock({_pos.x, _pos.z}) > _pos.y)
		return false;
	return dimension->biomeGetter->BiomeHasLightning(GetBiome({ _pos.x, _pos.z }));
}

Biome WorldManager::GetBiome(Int2 _wpos) {
	auto* chunk = GetChunkRaw(Int32_2{ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return dimension->biomeGetter->GetBiomeAtPoint(_wpos);
	EnsureClimate(*chunk);

	const int32_t localX = _wpos.x & 15;
	const int32_t localZ = _wpos.z & 15;
	return static_cast<Biome>(chunk->biomes.Get(localX * CHUNK_WIDTH + localZ));
}

void WorldManager::EnsureClimate(Chunk& _chunk) {
	if (_chunk.climateBaked)
		return;

	thread_local std::unique_ptr<double[]> climateBuffer;
	if (!climateBuffer)
		climateBuffer = std::make_unique<double[]>(size_t(CHUNK_AREA) * 3);
	double* temp = climateBuffer.get();
	double* humi = temp + CHUNK_AREA;
	double* weird = humi + CHUNK_AREA;

	dimension->biomeGetter->GenerateBiomeMap(_chunk.biomes, std::span<double>(temp, CHUNK_AREA),
	                                         std::span<double>(humi, CHUNK_AREA), std::span<double>(weird, CHUNK_AREA),
	                                         Int2{ _chunk.cpos.x * CHUNK_WIDTH, _chunk.cpos.z * CHUNK_WIDTH });
	for (int i = 0; i < CHUNK_AREA; ++i) {
		_chunk.temperature[i] = float(temp[i]);
		_chunk.humidity[i] = float(humi[i]);
	}
	_chunk.climateBaked = true;
}

double WorldManager::GetTemperatureAt(const Int2 _wpos) {
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0.5;
	EnsureClimate(*chunk);
	return double(chunk->GetTemperature({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) }));
}

double WorldManager::GetHumidityAt(const Int2 _wpos) {
	auto* chunk = GetChunkRaw({ _wpos.x >> 4, _wpos.z >> 4 });
	if (!IsChunkValid(chunk))
		return 0.5;
	EnsureClimate(*chunk);
	return double(chunk->GetHumidity({ uint8_t(_wpos.x & 15), uint8_t(_wpos.z & 15) }));
}
