#ifndef WITNESS_COMPARISON_INDEX_H
#define WITNESS_COMPARISON_INDEX_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "variation_unit.h"

struct indexed_attestation {
	std::uint32_t passage;
	std::uint32_t reading;
};

struct reading_relationship {
	enum flag : std::uint8_t {
		AGREES = 1 << 0,
		PRIOR = 1 << 1,
		POSTERIOR = 1 << 2,
		COMMON_ANCESTOR = 1 << 3,
		CLASSIC_EXPLAINED = 1 << 4
	};

	float weight = 0;
	std::uint8_t flags = 0;

	bool agrees() const { return (flags & AGREES) != 0; }
	bool prior() const { return (flags & PRIOR) != 0; }
	bool posterior() const { return (flags & POSTERIOR) != 0; }
	bool common_ancestor() const { return (flags & COMMON_ANCESTOR) != 0; }
	bool classic_explained() const { return (flags & CLASSIC_EXPLAINED) != 0; }
};

class witness_comparison_index {
	struct indexed_passage {
		std::vector<std::string> readings;
		std::vector<reading_relationship> relationships;
	};

	std::unordered_map<std::string, std::vector<indexed_attestation>> attestations;
	std::vector<indexed_passage> passages;

public:
	explicit witness_comparison_index(const std::vector<variation_unit> & units);
	const std::vector<indexed_attestation> & attestations_for(const std::string & witness_id) const;
	reading_relationship relationship(const indexed_attestation & primary, const indexed_attestation & secondary,
		const local_stemma & graph) const;
};

class witness_comparison_cache {
	std::once_flag initialized;
	std::unique_ptr<const witness_comparison_index> index;

public:
	const witness_comparison_index & get(const std::vector<variation_unit> & units);
};

#endif
