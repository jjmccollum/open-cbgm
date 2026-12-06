#include "witness_comparison_index.h"

using namespace std;

static reading_relationship classify_readings(const local_stemma & graph, const string & primary, const string & secondary) {
	reading_relationship relation;
	if (primary == secondary || graph.readings_agree(primary, secondary)) {
		relation.flags |= reading_relationship::AGREES;
		return relation;
	}
	//Otherwise, because we allow for cycles in the local stemma, it is necessary to check for a non-trivial path between the readings in both directions:
	const bool is_prior = graph.path_exists(primary, secondary);
	const bool is_posterior = graph.path_exists(secondary, primary);
	if (is_prior) {
		relation.flags |= reading_relationship::PRIOR;
	}
	if (is_posterior) {
		relation.flags |= reading_relationship::POSTERIOR;
		const auto path = graph.get_path(secondary, primary);
		relation.weight = path.weight;
		if (path.cardinality <= 1) {
			relation.flags |= reading_relationship::CLASSIC_EXPLAINED;
		}
	}
	//If the readings have no path connecting them in either direction, then check if they have a common ancestor:
	if (!is_prior && !is_posterior && graph.common_ancestor_exists(primary, secondary)) {
		relation.flags |= reading_relationship::COMMON_ANCESTOR;
	}
	return relation;
}

witness_comparison_index::witness_comparison_index(const vector<variation_unit> & units) {
	// Cap the quadratic table for passages with unusually many distinct readings.
	const size_t max_cached_readings = 128;
	passages.reserve(units.size());
	for (const auto & unit : units) {
		const uint32_t position = static_cast<uint32_t>(passages.size());
		passages.emplace_back();
		auto & passage = passages.back();
		unordered_map<string, uint32_t> reading_indices;
		for (const auto & attestation : unit.reading_support) {
			const auto entry = reading_indices.emplace(
				attestation.second, static_cast<uint32_t>(passage.readings.size()));
			if (entry.second) {
				passage.readings.push_back(attestation.second);
			}
			attestations[attestation.first].push_back({position, entry.first->second});
		}
		if (passage.readings.size() > max_cached_readings) {
			continue;
		}
		passage.relationships.reserve(passage.readings.size() * passage.readings.size());
		for (const auto & primary : passage.readings) {
			for (const auto & secondary : passage.readings) {
				passage.relationships.push_back(classify_readings(unit.stemma, primary, secondary));
			}
		}
	}
}

const vector<indexed_attestation> & witness_comparison_index::attestations_for(const string & witness_id) const {
	static const vector<indexed_attestation> empty;
	const auto found = attestations.find(witness_id);
	return found == attestations.end() ? empty : found->second;
}

reading_relationship witness_comparison_index::relationship(const indexed_attestation & primary,
		const indexed_attestation & secondary, const local_stemma & graph) const {
	const auto & passage = passages[primary.passage];
	if (passage.relationships.empty()) {
		return classify_readings(graph, passage.readings[primary.reading], passage.readings[secondary.reading]);
	}
	return passage.relationships[primary.reading * passage.readings.size() + secondary.reading];
}

const witness_comparison_index & witness_comparison_cache::get(const vector<variation_unit> & units) {
	// Several workers can start comparing witnesses from the same apparatus at once.
	call_once(initialized, [&] {
		index.reset(new witness_comparison_index(units));
	});
	return *index;
}
