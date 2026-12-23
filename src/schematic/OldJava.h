// Java's blocks and items up to 1.12: a number and a data value (0 to 15) where today's have names and states. From the
// table in OldJavaData.cpp (minecraft-data, MIT).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "nbt/Nbt.h"
#include "schematic/JavaBlocks.h"

namespace lamium::schematic {

/** Old blocks are given as number * 16 + data value: below this. */
constexpr int kOldBlocks = 4096;
/** What oldVariant gives is below this. */
constexpr int kOldVariants = 256;

/** The old block that 1.12 wrote by its name then ("minecraft:stone", variant=granite); nullopt: 1.12 had no such name. */
std::optional<int> oldJavaBlock(const JavaBlock &named);

/** Whether blocks have the names of 1.12, for files that do not say which version saved them. */
bool haveOldNames(const std::vector<JavaBlock> &blocks);

/** The old block that far from a cell, -1 for none. */
using OldAround = std::function<int(int dx, int dy, int dz)>;

/**
 * What an old block takes from those around it and its number does not tell: a wall's sides, a chest's other half, the
 * kind of a tall plant's upper half. 0 for most.
 */
int oldVariant(int old, const OldAround &around);

/** Whether an old block's kind or state is kept in its block entity: a bed's colour, whose skull it is, what a pot holds. */
bool isKeptInData(int old);

/** An old block by today's names (1.13's), nullopt for a number no block had. data: its block entity, if there is one. */
std::optional<JavaBlock> todaysJavaBlock(int old, int variant = 0, const nbt::Compound *data = nullptr);

/** Rewrites an old block entity the way 1.13 has it: items by a name of their own instead of a damage value. */
void upgradeOldData(nbt::Compound &data);
/** The same for an entity, and its name. */
void upgradeOldEntity(nbt::Compound &entity);

namespace detail {
extern const unsigned char kOldJavaDeflated[];
extern const unsigned long kOldJavaDeflatedSize;
extern const unsigned long kOldJavaSize;
} // namespace detail

} // namespace lamium::schematic
