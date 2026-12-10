#include <bits/stdc++.h>
using namespace std;

// Generate N distinct random node IDs in 0..ring_size-1, sorted
vector<long long> generate_nodes(long long ring_size, int N) {
    vector<long long> ids(ring_size);
    iota(ids.begin(), ids.end(), 0);
    random_shuffle(ids.begin(), ids.end());
    ids.resize(N);
    sort(ids.begin(), ids.end());
    return ids;
}

// Build successor array
vector<long long> build_successors(const vector<long long>& node_ids) {
    int n = node_ids.size();
    vector<long long> succ(n);
    for (int i = 0; i < n; ++i) {
        succ[i] = node_ids[(i + 1) % n];
    }
    return succ;
}

// Generate basis sequence b_i = 3*b_{i-1} - b_{i-2}, b0=1, b1=3
void generate_sequence(int m, vector<long long>& b) {
    b.resize(m + 2);
    b[0] = 1;
    b[1] = 5;
    for (int i = 2; i <= m + 1; ++i) {
        b[i] = 5LL * b[i - 1] - b[i - 2];
    }
}

// Build finger tables
vector<vector<long long>> build_basis_fingers(const vector<long long>& node_ids,
                                              int m, long long ring_size,
                                              const vector<long long>& basis_jumps) {
    int n = node_ids.size();
    vector<vector<long long>> finger(n, vector<long long>(m));
    for (int i = 0; i < n; ++i) {
        long long nid = node_ids[i];
        for (int j = 0; j < m; ++j) {
            long long target = (nid + basis_jumps[j]) % ring_size;
            auto it = lower_bound(node_ids.begin(), node_ids.end(), target);
            finger[i][j] = (it == node_ids.end()) ? node_ids[0] : *it;
        }

        // ====================== ADDED BY GROK ======================
        // Prints number of unique fingers for every online node
        set<long long> unique_fingers(finger[i].begin(), finger[i].end());
    //    cout << "for node " << node_ids[i] 
    //         << " the number of unique fingers are " 
    //        << unique_fingers.size() << endl;
        // ===========================================================
    }
    return finger;
}

// Lookup + path recording (correct modular greedy)
pair<int, vector<long long>> lookup_with_path(long long start_id, long long key,
                                              const vector<long long>& node_ids,
                                              const vector<long long>& successor,
                                              const vector<vector<long long>>& finger,
                                              int m, long long ring_size) {
    auto it = lower_bound(node_ids.begin(), node_ids.end(), start_id);
    if (it == node_ids.end() || *it != start_id) return {-1, {}};
    int idx = it - node_ids.begin();

    vector<long long> path;
    path.push_back(start_id);

    int hops = 0;

    if (key == start_id) return {0, path};

    while (true) {
        long long curr = node_ids[idx];
        long long succ = successor[idx];

        bool responsible = false;
        if (curr < succ) {
            responsible = (curr < key && key <= succ);
        } else {
            responsible = (curr < key) || (key <= succ);
        }

        if (responsible) return {hops, path};

        long long next_id = curr;
        long long dist_key = (key - curr + ring_size) % ring_size;

        for (int j = m - 1; j >= 0; --j) {
            long long f = finger[idx][j];
            long long dist_f = (f - curr + ring_size) % ring_size;
            if (dist_f > 0 && dist_f < dist_key) {
                next_id = f;
                break;
            }
        }

        if (next_id == curr) next_id = succ;

        auto next_it = lower_bound(node_ids.begin(), node_ids.end(), next_id);
        if (next_it == node_ids.end() || *next_it != next_id) return {-1, path};
        idx = next_it - node_ids.begin();

        path.push_back(next_id);
        hops++;

        if (hops > m * 6) return {-999, path};
    }
}

int main() {
    int m, N, K;
    cout << "Enter m, N (number of nodes), K (number of lookups): ";
    cin >> m >> N >> K;

    if (N <= 0 || K <= 0) {
        cout << "Error: N and K must be positive." << endl;
        return 1;
    }

    vector<long long> b;
    generate_sequence(m, b);

    long long original_ring_size = 2147483648;//b[m];
    cout << " b[m] is " << original_ring_size << endl;
    int lox = static_cast<int>(floor(log2(original_ring_size)));
    cout << " Log power is " << lox << endl;

    if (lox > 63) {
        cout << "Error: log2(b[m+1]) > 63 — shift overflow." << endl;
        return 1;
    }
    long long ring_size = 2147483648; // 1LL << lox-1;
    cout << " Number of Nodes to be handled are " << ring_size << " by " << m << " basis coefficients " << endl;

    if (m > 25) {
        cout << "Warning: large m — possible long long overflow in sequence." << endl;
    }

    if (N > ring_size) N = ring_size;

    cout << "\nRing size = " << ring_size
         << "    Nodes = " << N << "    Lookups = " << K << "\n\n";

    // Generate N distinct random node IDs
    vector<long long> node_ids = generate_nodes(ring_size, N);
    vector<long long> successor = build_successors(node_ids);

    // Basis jumps = b_0 to b_{m-1}
    vector<long long> basis_jumps;
    for (int i = 0; i < m; ++i) {
        basis_jumps.push_back(b[i]);
    }

    cout << "Basis jumps: ";
    for (auto j : basis_jumps) cout << j << " ";
    cout << endl;

    vector<vector<long long>> finger = build_basis_fingers(node_ids, m, ring_size, basis_jumps);

    // ====================== AVERAGE UNIQUE FINGERS (exactly as in the paper) ======================
    double sum_unique = 0.0;
    for (int i = 0; i < N; ++i) {
        set<long long> unique_fingers(finger[i].begin(), finger[i].end());
        sum_unique += unique_fingers.size();
    }
    double avg_unique = (N > 0) ? sum_unique / N : 0.0;
    cout << "\n=== Average number of unique fingers per node (Basis) : "
         << fixed << setprecision(2) << avg_unique << " ===\n\n";
    // ===========================================================================================

    double total_hops = 0.0;
    int valid_count = 0;
    int maxHops = 0;
    long long maxHopsKey = 0;

    cout << "=== Random lookups (" << N << " nodes) ===\n";

    srand(time(0));
    clock_t start_time = clock();

    for (int i = 0; i < K; ++i) {
       // int start_idx = 0 ; //;
       int start_idx =rand() % N;
        long long start_id = node_ids[start_idx];
       // long long key = i; //rand() % ring_size;
       long long key = rand() % ring_size;

        auto [hops, path] = lookup_with_path(start_id, key, node_ids, successor, finger, m, ring_size);

        if (hops >= 0) {
            if (hops > maxHops) {
                maxHops = hops;
                maxHopsKey = key;
            }
            total_hops += hops;
            valid_count++;

            if (i < 30650 && i> 30635) {
                cout << "Lookup #" << (i+1) << "  key = " << key
                     << "  from " << start_id << "  →  ";
                for (size_t j = 0; j < path.size(); ++j) {
                    cout << path[j];
                    if (j + 1 < path.size()) cout << " → ";
                }
                cout << "   (" << hops << " hops)\n";
            }
        } else if (hops == -999) {
            cout << "Warning: Lookup #" << (i+1) << " infinite loop detected." << endl;
        }
    }

    clock_t end_time = clock();
    double time_taken = double(end_time - start_time) / CLOCKS_PER_SEC;

    double avg = (valid_count > 0) ? total_hops / valid_count : 0.0;
    cout << "\nAverage hops (over " << valid_count << " successful lookups): "
         << fixed << setprecision(2) << avg << "\n";
    cout << "Maximum Hops Taken by Basis is " << maxHops << endl;
    cout << "Maximum Hops Occurred at key " << maxHopsKey << endl;
    cout << "Time taken: " << fixed << setprecision(2) << time_taken << " seconds\n\n";

    // Full ring longest distance
    cout << "===  ring  " << N << " nodes present) ===\n";

    vector<long long> full_ids(ring_size);
    iota(full_ids.begin(), full_ids.end(), 0);

    vector<long long> full_succ = build_successors(full_ids);
    vector<vector<long long>> full_finger = build_basis_fingers(node_ids, m, ring_size, basis_jumps);

//    long long start_id = full_ids[0];
//    long long target = (start_id + ring_size - 1) % ring_size;

 //   auto [hops, path] = lookup_with_path(start_id, target, full_ids, full_succ, full_finger, m, ring_size);

//    cout << "Longest distance lookup\n";
//    cout << "From node " << start_id << "  →  key = " << target
//         << "  (distance " << (ring_size - 1) << ")\n";
  //  cout << "Path:  ";
//    for (size_t i = 0; i < path.size(); ++i) {
//        cout << path[i];
//        if (i + 1 < path.size()) cout << " → ";
 //   }
  //  cout << "\nHops = " << hops << "\n";

    return 0;
}
