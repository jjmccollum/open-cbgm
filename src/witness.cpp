/*
 * witness.cpp
 *
 *  Created on: Oct 24, 2019
 *      Author: jjmccollum
 */

#include <cstdint>
#include <iostream>
#include <limits>
#include <string>
#include <vector>
#include <list>
#include <unordered_map>
#include <algorithm>

#include <roaring/roaring.hh>
#include "witness.h"
#include "set_cover_solver.h"
#include "apparatus.h"
#include "variation_unit.h"
#include "local_stemma.h"
#include "witness_comparison_index.h"

using namespace std;
using namespace roaring;

namespace {

struct comparison_buffers {
	vector<uint32_t> extant;
	vector<uint32_t> agreements;
	vector<uint32_t> prior;
	vector<uint32_t> posterior;
	vector<uint32_t> norel;
	vector<uint32_t> unclear;
	vector<uint32_t> explained;

	void clear() {
		extant.clear();
		agreements.clear();
		prior.clear();
		posterior.clear();
		norel.clear();
		unclear.clear();
		explained.clear();
	}
};

struct ranked_ancestor {
	const genealogical_comparison * comparison;
	uint64_t agreements;
};

void populate_bitmap(Roaring & bitmap, const vector<uint32_t> & passages) {
	if (passages.empty()) {
		return;
	}
	bitmap.addMany(passages.size(), passages.data());
	bitmap.runOptimize();
	bitmap.shrinkToFit();
}

} // namespace

/**
 * Default constructor.
 */
witness::witness() {

}

/**
 * Constructs a witness using its ID and a textual apparatus, 
 * as well as an optional flag indicating whether the "classic" calculation of costs and explained readings should be used.
 */
witness::witness(const string & _id, const apparatus & app, bool classic) {
	//Set its ID:
	id = _id;
	//Now populate the its map of genealogical_comparisons, keyed by witness ID:
	const auto & list_wit = app.list_wit;
	genealogical_comparisons.reserve(list_wit.size());
	const auto & index = app.comparison_cache->get(app.variation_units);
	const auto & primary_attestations = index.attestations_for(id);
	comparison_buffers buffers;
	for (const string & other_id : list_wit) {
		//Initialize a genealogical_comparison data structure in place for this witness:
		auto inserted = genealogical_comparisons.emplace(other_id, genealogical_comparison());
		genealogical_comparison & comp = inserted.first->second;
		if (!inserted.second) {
			comp = genealogical_comparison();
		}
		comp.primary_wit = id;
		comp.secondary_wit = other_id;
		comp.cost = 0;

		if (other_id == id) {
			buffers.extant.clear();
			buffers.extant.reserve(primary_attestations.size());
			for (const auto & attestation : primary_attestations) {
				buffers.extant.push_back(attestation.passage);
			}
			populate_bitmap(comp.extant, buffers.extant);
			comp.agreements = comp.extant;
			comp.explained = comp.extant;
			continue;
		}

		buffers.clear();
		const auto & secondary_attestations = index.attestations_for(other_id);
		auto primary = primary_attestations.begin();
		auto secondary = secondary_attestations.begin();
		// Walk the passages both witnesses attest in collation order.
		while (primary != primary_attestations.end() && secondary != secondary_attestations.end()) {
			if (primary->passage < secondary->passage) {
				++primary;
				continue;
			}
			if (secondary->passage < primary->passage) {
				++secondary;
				continue;
			}
			const uint32_t passage = primary->passage;
			buffers.extant.push_back(passage);
			if (primary->reading == secondary->reading) {
				buffers.agreements.push_back(passage);
				buffers.explained.push_back(passage);
				++primary;
				++secondary;
				continue;
			}
			const auto relation = index.relationship(*primary, *secondary, app.variation_units[passage].stemma);
			++primary;
			++secondary;

			if (relation.agrees()) {
				buffers.agreements.push_back(passage);
				buffers.explained.push_back(passage);
				continue;
			}
			if (relation.prior()) {
				buffers.prior.push_back(passage);
			}
			if (relation.posterior()) {
				buffers.posterior.push_back(passage);
				//The classic criterion is that only a reading equivalent or directly prior to another reading explains it:
				if (!classic || relation.classic_explained()) {
					buffers.explained.push_back(passage);
				}
				//The open-cbgm criterion is more relaxed; any equivalent or prior reading explains another,
				//and the cost is equal to the length of the path from the prior reading to the posterior reading:
				if (!classic) {
					comp.cost += relation.weight;
				}
			}
			if (!relation.prior() && !relation.posterior()) {
				if (relation.common_ancestor()) {
					buffers.norel.push_back(passage);
				} else {
					buffers.unclear.push_back(passage);
				}
			}
			//The classic calculation of costs is just 1 in the case of any disagreement:
			if (classic) {
				comp.cost += 1;
			}
		}
		populate_bitmap(comp.extant, buffers.extant);
		populate_bitmap(comp.agreements, buffers.agreements);
		populate_bitmap(comp.prior, buffers.prior);
		populate_bitmap(comp.posterior, buffers.posterior);
		populate_bitmap(comp.norel, buffers.norel);
		populate_bitmap(comp.unclear, buffers.unclear);
		populate_bitmap(comp.explained, buffers.explained);
	}
	//Next, populate this witness's list of potential ancestors:
	potential_ancestor_ids = list<string>();
	potential_ancestors.clear();
	//Start by collecting comparisons with genealogically prior witnesses in collation order:
	vector<ranked_ancestor> ancestors;
	ancestors.reserve(list_wit.size());
	for (const string & other_id : list_wit) {
		const auto & comp = genealogical_comparisons.at(other_id);
		if (comp.posterior.cardinality() > comp.prior.cardinality()) {
			ancestors.push_back({&comp, comp.agreements.cardinality()});
		}
	}
	//Then sort this list by number of agreements:
	stable_sort(ancestors.begin(), ancestors.end(), [](const ranked_ancestor & c1, const ranked_ancestor & c2) {
		return c1.agreements > c2.agreements;
	});
	//Now iterate through the sorted list,
	//copying only the IDs and precomputed textual-flow metadata of genealogically prior witnesses:
	potential_ancestors.reserve(ancestors.size());
	int rank = -1;
	uint64_t prev_agreements = numeric_limits<uint64_t>::max();
	for (const auto & ancestor : ancestors) {
		if (ancestor.agreements != prev_agreements) {
			prev_agreements = ancestor.agreements;
			++rank;
		}
		const auto & comp = *ancestor.comparison;
		const float strength = float(comp.posterior.cardinality() - comp.prior.cardinality()) / float(comp.extant.cardinality());
		potential_ancestor_ids.push_back(comp.secondary_wit);
		potential_ancestors.push_back({comp.secondary_wit, rank, strength});
	}
	//Initialize the stemmatic ancestors list as empty:
	stemmatic_ancestor_ids = list<string>();
}

/**
 * Alternative constructor for a witness using an ID and a list of genealogical comparisons.
 * The list of genealogical comparisons should be ordered by secondary witness ID 
 * according to the order in which the witnesses are listed in the apparatus's list_wit member.
 */
witness::witness(const string & _id, const list<genealogical_comparison> & _genealogical_comparisons) {
	//Set its ID:
	id = _id;
	//Then populate the its map of genealogical_comparisons, keyed by witness ID:
	genealogical_comparisons.reserve(_genealogical_comparisons.size());
	vector<ranked_ancestor> ancestors;
	ancestors.reserve(_genealogical_comparisons.size());
	for (const auto & comp : _genealogical_comparisons) {
		genealogical_comparisons[comp.secondary_wit] = comp;
		if (comp.posterior.cardinality() > comp.prior.cardinality()) {
			ancestors.push_back({&comp, comp.agreements.cardinality()});
		}
	}
	//Next, populate this witness's list of potential ancestors:
	potential_ancestor_ids = list<string>();
	potential_ancestors.clear();
	//Sort genealogically prior comparisons by number of agreements, preserving collation order on ties:
	stable_sort(ancestors.begin(), ancestors.end(), [](const ranked_ancestor & c1, const ranked_ancestor & c2) {
		return c1.agreements > c2.agreements;
	});
	potential_ancestors.reserve(ancestors.size());
	int rank = -1;
	uint64_t prev_agreements = numeric_limits<uint64_t>::max();
	for (const auto & ancestor : ancestors) {
		if (ancestor.agreements != prev_agreements) {
			prev_agreements = ancestor.agreements;
			++rank;
		}
		const auto & comp = *ancestor.comparison;
		const float strength = float(comp.posterior.cardinality() - comp.prior.cardinality()) / float(comp.extant.cardinality());
		potential_ancestor_ids.push_back(comp.secondary_wit);
		potential_ancestors.push_back({comp.secondary_wit, rank, strength});
	}
	//Initialize the stemmatic ancestors list as empty:
	stemmatic_ancestor_ids = list<string>();
}

/**
 * Default destructor.
 */
witness::~witness() {

}

/**
 * Returns the ID of this witness.
 */
string witness::get_id() const {
	return id;
}

/**
 * Returns this witness's map of genealogical comparisons, keyed by witness ID.
 */
unordered_map<string, genealogical_comparison> witness::get_genealogical_comparisons() const {
	return genealogical_comparisons;
}

/**
 * Returns a genealogical comparison between this witness and the witness with the given ID.
 */
genealogical_comparison witness::get_genealogical_comparison_for_witness(const string & other_id) const {
	return genealogical_comparisons.at(other_id);
}

/**
 * Returns a list of this witness's potential ancestors' IDs, sorted by pregenealogical coherence.
 */
list<string> witness::get_potential_ancestor_ids() const {
	return potential_ancestor_ids;
}

/**
 * Returns a list of all minimum-cost substemmata for this witness.
 * Optionally, an upper bound on substemma cost can be specified,
 * in which case all substemmata within that cost bound will be returned.
 * A boolean flag indicating whether a single solution is desired can also be specified,
 * in which case the cost bound will be ignored and an optimized version of the branch-and-bound procedure will be used.
 */
list<set_cover_solution> witness::get_substemmata(float ub, bool single_solution) const {
	return get_substemmata(ub, single_solution, set_cover_tie_policy::preserve_existing);
}

list<set_cover_solution> witness::get_substemmata(float ub, bool single_solution, set_cover_tie_policy tie_policy) const {
	list<set_cover_solution> substemmata = list<set_cover_solution>();
	//Populate a vector of set cover rows using genealogical comparisons with this witness's potential ancestors:
	vector<set_cover_row> rows = vector<set_cover_row>();
	for (string ancestor_id : potential_ancestor_ids) {
		genealogical_comparison comp = genealogical_comparisons.at(ancestor_id);
		set_cover_row row;
		row.id = ancestor_id;
		row.agreements = comp.agreements;
		row.explained = comp.explained;
		row.cost = comp.cost;
		rows.push_back(row);
	}
	//Sort this vector by increasing cost and decreasing number of agreements:
	stable_sort(begin(rows), end(rows), [](const set_cover_row & r1, const set_cover_row & r2) {
		return r1.cost < r2.cost ? true : (r1.cost > r2.cost ? false : (r1.agreements.cardinality() > r2.agreements.cardinality()));
	});
	//Initialize the bitmap of the target set to be covered:
	Roaring target = genealogical_comparisons.at(id).extant;
	//Then populate the rows of this table using the solver:
	set_cover_solver solver = (ub > 0 && !single_solution) ? set_cover_solver(rows, target, ub) : set_cover_solver(rows, target);
	solver.solve(substemmata, single_solution, tie_policy);
	return substemmata;
 }

/**
 * Populates this witness's substemma with the witness IDs in the given list.
 */
void witness::set_stemmatic_ancestor_ids(const list<string> & witnesses) {
	stemmatic_ancestor_ids = list<string>(witnesses);
	return;
}

/**
 * Returns this witness's list of stemmatic ancestor IDs.
 */
list<string> witness::get_stemmatic_ancestor_ids() const {
	return stemmatic_ancestor_ids;
}


