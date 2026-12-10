// chord_node.cpp
// Corrected Real Multi-process Chord (m = 31)
// Fixed: proper ring formation (correct successors) + hop counting + logging
// Compile: g++ -std=c++17 -O2 -pthread chord_node.cpp -o chord_node

#include <bits/stdc++.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <random>
#include <fstream>

using namespace std;
using namespace std::chrono;

const int M = 31;
const long long RING_SIZE = 1LL << M;
void print_chord_fingers() {
    cout << "[Chord] Number of fingers (degree) = " << M << endl;
    cout << "[Chord] Finger jumps: ";
    for (int i = 0; i < M; i++) {
        cout << (1LL << i);
        if (i + 1 < M) cout << " ";
    }
    cout << endl << endl;
}
const string STABILITY_FILE = "stability_results.txt";

struct Metrics {
    atomic<uint64_t> msgs_sent{0}, msgs_recv{0};
    atomic<uint64_t> bytes_sent{0}, bytes_recv{0};
    atomic<int>     active_conns{0};
    atomic<uint64_t> lookups{0};
    atomic<uint64_t> successful_lookups{0};
    atomic<uint64_t> failed_lookups{0};
    atomic<uint64_t> total_hops{0};
    atomic<uint64_t> total_lookup_us{0};
    atomic<uint64_t> stabilize_calls{0};
    atomic<uint64_t> fix_fingers_calls{0};
    atomic<uint64_t> maintenance_msgs{0};
    atomic<uint64_t> maintenance_hops{0};

    void print(const string& label = "") {
        cout << "\n========== METRICS " << label << " ==========\n";
        cout << "Messages Sent/Received // Message overhead : " << msgs_sent << " / " << msgs_recv << "\n";
        cout << "Bytes Sent/Received // Bandwidth / Communication cost : " << bytes_sent << " / " << bytes_recv << "\n";
        cout << "Active connections : " << active_conns << "\n";
        cout << "Lookups performed : " << lookups << "\n";
        cout << "Successful lookups // Routing success count : " << successful_lookups << "\n";
        cout << "Failed lookups : " << failed_lookups << "\n";
        if (lookups > 0) {
            double fail_rate = 100.0 * (double)failed_lookups / lookups;
            cout << fixed << setprecision(3);
            cout << "Failure rate // Routing success ratio (inverse) : " << fail_rate << " %\n";
        }
        if (successful_lookups > 0) {
            double avg_hops = (double)total_hops / successful_lookups;
            double avg_ms   = (double)total_lookup_us / successful_lookups / 1000.0;
            cout << "Average hops : " << avg_hops << "\n";
            cout << "Lookup latency // Average latency : " << avg_ms << " ms\n";
        }
        cout << "\n--- Routing Table Maintenance ---\n";
        cout << "stabilize() calls : " << stabilize_calls << "\n";
        cout << "fix_fingers() calls : " << fix_fingers_calls << "\n";
        cout << "Maintenance messages // Routing-table maintenance overhead : " << maintenance_msgs << "\n";
        cout << "Maintenance hops : " << maintenance_hops << "\n";
        cout << "==============================================\n\n";
        cout.flush();
    }
};

struct NodeInfo {
    long long id = -1;
    string ip = "127.0.0.1";
    int port = 0;
    bool valid() const { return id >= 0; }
    string str() const { return to_string(id) + "@" + ip + ":" + to_string(port); }
    bool operator==(const NodeInfo& o) const { return id == o.id && port == o.port; }
};

class ChordNode {
public:
    long long id;
    string ip;
    int port;
    NodeInfo successor, predecessor;
    vector<NodeInfo> finger;
    int next_finger = 0;

    Metrics metrics;
    mutex state_mtx;
    atomic<bool> running{true};
    int listen_fd = -1;

    steady_clock::time_point start_time;
    int stable_rounds = 0;
    bool fingers_stabilized = false;
    double stability_time_sec = -1.0;
    int rounds_to_stabilize = 0;

    ChordNode(long long _id, string _ip, int _port) : id(_id), ip(_ip), port(_port) {
        finger.resize(M);
        for (int i = 0; i < M; i++) finger[i] = {id, ip, port};
        successor = {id, ip, port};
        predecessor = {-1, "", 0};
        start_time = steady_clock::now();
    }

    // ========== CRITICAL FIX ==========
    static bool in_interval(long long x, long long a, long long b, bool inclusive_end = true) {
        if (a == b) {
            // Single node owns the whole ring
            return true;
        }
        if (a < b) {
            return inclusive_end ? (a < x && x <= b) : (a < x && x < b);
        }
        // wrap-around
        return inclusive_end ? (x > a || x <= b) : (x > a || x < b);
    }

    int connect_to(const NodeInfo& n) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(n.port);
        inet_pton(AF_INET, n.ip.c_str(), &addr.sin_addr);
        struct timeval tv{2, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
            close(fd);
            return -1;
        }
        metrics.active_conns++;
        return fd;
    }

    void close_conn(int fd) {
        if (fd >= 0) {
            close(fd);
            metrics.active_conns--;
        }
    }

    bool send_line(int fd, const string& s) {
        string msg = s + "\n";
        ssize_t n = ::send(fd, msg.c_str(), msg.size(), MSG_NOSIGNAL);
        if (n > 0) {
            metrics.msgs_sent++;
            metrics.bytes_sent += n;
            return true;
        }
        return false;
    }

    string recv_line(int fd) {
        string line;
        char c;
        while (true) {
            ssize_t n = recv(fd, &c, 1, 0);
            if (n <= 0) return "";
            metrics.bytes_recv += n;
            if (c == '\n') break;
            line += c;
        }
        metrics.msgs_recv++;
        return line;
    }

    string rpc(const NodeInfo& target, const string& request, bool is_maintenance = false) {
        int fd = connect_to(target);
        if (fd < 0) return "ERROR";
        if (!send_line(fd, request)) {
            close_conn(fd);
            return "ERROR";
        }
        string reply = recv_line(fd);
        close_conn(fd);
        if (is_maintenance) metrics.maintenance_msgs++;
        return reply;
    }

    NodeInfo find_successor(long long key, int& hops, bool is_maintenance = false) {
        hops = 0;

        NodeInfo succ;
        {
            lock_guard<mutex> lock(state_mtx);
            succ = successor;
        }

        // Key belongs to my successor
        if (in_interval(key, id, succ.id)) {
            return succ;
        }

        // I am alone
        if (succ.id == id) {
            return succ;
        }

        NodeInfo n0 = closest_preceding_finger(key);
        if (n0.id == id) {
            return succ;
        }

        string reply = rpc(n0, "FIND_SUCCESSOR " + to_string(key), is_maintenance);
        if (reply == "ERROR" || reply.empty()) {
            return succ;
        }

        stringstream ss(reply);
        NodeInfo res;
        int remote_hops = 0;
        ss >> res.id >> res.ip >> res.port >> remote_hops;
        hops = remote_hops + 1;

        if (is_maintenance) metrics.maintenance_hops += hops;
        return res;
    }

    NodeInfo find_successor_remote(const NodeInfo& ask, long long key, int& hops) {
        string reply = rpc(ask, "FIND_SUCCESSOR " + to_string(key));
        if (reply == "ERROR" || reply.empty()) {
            hops = 0;
            return {-1, "", 0};
        }
        stringstream ss(reply);
        NodeInfo res;
        int h = 0;
        ss >> res.id >> res.ip >> res.port >> h;
        hops = h;
        return res;
    }

    NodeInfo closest_preceding_finger(long long key) {
        lock_guard<mutex> lock(state_mtx);
        for (int i = M - 1; i >= 0; i--) {
            if (finger[i].valid() && in_interval(finger[i].id, id, key, false))
                return finger[i];
        }
        return {id, ip, port};
    }

    void stabilize() {
        metrics.stabilize_calls++;
        NodeInfo x;
        {
            lock_guard<mutex> lock(state_mtx);
            x = successor;
        }
        if (!x.valid()) return;

        string reply = rpc(x, "GET_PREDECESSOR", true);
        if (reply == "ERROR" || reply.empty()) return;

        stringstream ss(reply);
        NodeInfo pred;
        ss >> pred.id >> pred.ip >> pred.port;

        {
            lock_guard<mutex> lock(state_mtx);
            if (pred.valid() && in_interval(pred.id, id, successor.id, false)) {
                successor = pred;
            }
            x = successor;
        }
        rpc(x, "NOTIFY " + to_string(id) + " " + ip + " " + to_string(port), true);
    }

    void notify(const NodeInfo& n) {
        lock_guard<mutex> lock(state_mtx);
        if (!predecessor.valid() || in_interval(n.id, predecessor.id, id, false)) {
            predecessor = n;
        }
    }

    void write_stability_result() {
        ofstream ofs(STABILITY_FILE, ios::app);
        if (ofs.is_open()) {
            ofs << id << " " << fixed << setprecision(3)
                << stability_time_sec << " " << rounds_to_stabilize << "\n";
        }
    }

    void fix_fingers() {
        metrics.fix_fingers_calls++;
        next_finger = (next_finger + 1) % M;
        long long target = (id + (1LL << next_finger)) % RING_SIZE;
        int hops = 0;
        NodeInfo s = find_successor(target, hops, true);

        bool changed = false;
        {
            lock_guard<mutex> lock(state_mtx);
            if (!(finger[next_finger] == s)) changed = true;
            finger[next_finger] = s;
        }

        if (!fingers_stabilized) {
            if (!changed) stable_rounds++;
            else stable_rounds = 0;

            if (stable_rounds >= 8) {
                fingers_stabilized = true;
                stability_time_sec = duration<double>(steady_clock::now() - start_time).count();
                rounds_to_stabilize = (int)metrics.fix_fingers_calls;
                cout << "[Node " << id << "] Fingers stabilized in "
                     << fixed << setprecision(1) << stability_time_sec
                     << " s (" << rounds_to_stabilize << " rounds)" << endl;
                write_stability_result();
            }
        }
    }

    void create() {
        lock_guard<mutex> lock(state_mtx);
        predecessor = {-1, "", 0};
        successor = {id, ip, port};
        for (int i = 0; i < M; i++) finger[i] = successor;
        cout << "[Node " << id << "] Created new ring" << endl;
    }

    void join(const NodeInfo& existing) {
        {
            lock_guard<mutex> lock(state_mtx);
            predecessor = {-1, "", 0};
        }
        int hops = 0;
        NodeInfo s = find_successor_remote(existing, id, hops);
        {
            lock_guard<mutex> lock(state_mtx);
            successor = s;
            for (int i = 0; i < M; i++) finger[i] = s;
        }
        cout << "[Node " << id << "] Joined ring, successor = " << s.str() << endl;
    }

    void handle_client(int client_fd) {
        string line = recv_line(client_fd);
        if (line.empty()) {
            close_conn(client_fd);
            return;
        }
        stringstream ss(line);
        string cmd;
        ss >> cmd;

        if (cmd == "FIND_SUCCESSOR") {
            long long key; ss >> key;
            int hops = 0;
            NodeInfo s = find_successor(key, hops);
            string reply = to_string(s.id) + " " + s.ip + " " + to_string(s.port) + " " + to_string(hops);
            send_line(client_fd, reply);
        }
        else if (cmd == "GET_PREDECESSOR") {
            lock_guard<mutex> lock(state_mtx);
            if (predecessor.valid())
                send_line(client_fd, to_string(predecessor.id) + " " + predecessor.ip + " " + to_string(predecessor.port));
            else
                send_line(client_fd, "-1 0.0.0.0 0");
        }
        else if (cmd == "NOTIFY") {
            NodeInfo n; ss >> n.id >> n.ip >> n.port;
            notify(n);
            send_line(client_fd, "OK");
        }
        else if (cmd == "GET_SUCCESSOR") {
            lock_guard<mutex> lock(state_mtx);
            send_line(client_fd, to_string(successor.id) + " " + successor.ip + " " + to_string(successor.port));
        }
        else if (cmd == "PING") {
            send_line(client_fd, "PONG");
        }
        else {
            send_line(client_fd, "UNKNOWN");
        }
        close_conn(client_fd);
    }

    void accept_loop() {
        while (running) {
            sockaddr_in client_addr{};
            socklen_t len = sizeof(client_addr);
            int client_fd = accept(listen_fd, (sockaddr*)&client_addr, &len);
            if (client_fd < 0) continue;
            metrics.active_conns++;
            thread(&ChordNode::handle_client, this, client_fd).detach();
        }
    }

    void maintenance_loop() {
        while (running) {
            stabilize();
            fix_fingers();
            this_thread::sleep_for(milliseconds(1500));
        }
    }

    void start_server() {
        listen_fd = socket(AF_INET, SOCK_STREAM, 0);
        int opt = 1;
        setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr.s_addr = INADDR_ANY;
        if (bind(listen_fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
            perror("bind");
            exit(1);
        }
        listen(listen_fd, 256);
        cout << "[Node " << id << "] Listening on port " << port << endl;
        thread(&ChordNode::accept_loop, this).detach();
        thread(&ChordNode::maintenance_loop, this).detach();
    }
};

void print_stability_average() {
    ifstream ifs(STABILITY_FILE);
    if (!ifs.is_open()) {
        cout << "No stability results found yet.\n";
        return;
    }
    double sum_time = 0;
    long long sum_rounds = 0;
    int count = 0;
    long long id; double t; int r;
    while (ifs >> id >> t >> r) {
        sum_time += t;
        sum_rounds += r;
        count++;
    }
    if (count == 0) {
        cout << "No stability results found yet.\n";
        return;
    }
    cout << "\n===== FINGER STABILITY AVERAGE (all nodes) =====\n";
    cout << "Number of nodes reported : " << count << "\n";
    cout << fixed << setprecision(2);
    cout << "Convergence time / Stabilization time // Average time to stabilize : "
         << (sum_time / count) << " seconds\n";
    cout << "Average fix_fingers rounds needed : " << ((double)sum_rounds / count) << "\n";
    cout << "===============================================\n\n";
}

int main(int argc, char* argv[]) {
    cout.setf(ios::unitbuf);
    cerr.setf(ios::unitbuf);

    if (argc < 3) {
        cerr << "Usage:\n"
             << "  " << argv[0] << " <port> create\n"
             << "  " << argv[0] << " <port> join <ip> <port>\n"
             << "  " << argv[0] << " <port> bench <N>\n"
             << "  " << argv[0] << " <port> stability\n";
        return 1;
    }

    int port = stoi(argv[1]);
    string cmd = argv[2];
    //long long id = port % RING_SIZE;
    long long id = (static_cast<long long>(port) * 2654435761LL) % RING_SIZE;

    if (cmd == "stability") {
        print_stability_average();
        return 0;
    }

    if (cmd == "bench") {
        if (argc < 4) {
            cerr << "bench needs number of lookups\n";
            return 1;
        }
        long long N = stoll(argv[3]);
        if (N <= 0) N = 10000;

        ChordNode client(id, "127.0.0.1", port);
        NodeInfo boot{port % RING_SIZE, "127.0.0.1", port};

        cout << "Starting benchmark: " << N << " random lookups\n";
        mt19937_64 rng(steady_clock::now().time_since_epoch().count());
        uniform_int_distribution<long long> dist(0, RING_SIZE - 1);

        auto start_all = steady_clock::now();
        for (long long i = 0; i < N; ++i) {
            long long key = dist(rng);
            int hops = 0;
            auto t1 = steady_clock::now();
            NodeInfo s = client.find_successor_remote(boot, key, hops);
            auto t2 = steady_clock::now();
            uint64_t us = duration_cast<microseconds>(t2 - t1).count();

            client.metrics.lookups++;
            if (s.valid()) {
                client.metrics.successful_lookups++;
                client.metrics.total_hops += hops;
                client.metrics.total_lookup_us += us;
            } else {
                client.metrics.failed_lookups++;
            }
            if ((i + 1) % 50000 == 0)
                cout << "  completed " << (i + 1) << " / " << N << "\r" << flush;
        }
        auto end_all = steady_clock::now();
        double total_sec = duration<double>(end_all - start_all).count();

        cout << "\n\n===== BENCH FINISHED =====\n";
        cout << "Total lookups      : " << N << "\n";
        cout << "Total time         : " << fixed << setprecision(2) << total_sec << " s\n";
        cout << "Throughput // Lookups per second : " << (N / total_sec) << "\n";
        client.metrics.print("[BENCH]");
        return 0;
    }

    if (cmd == "create") {
     print_chord_fingers();          // ← add this
        ofstream ofs(STABILITY_FILE, ios::trunc);
        ofs.close();
    }

    ChordNode node(id, "127.0.0.1", port);
    node.start_server();

    if (cmd == "create") {
        node.create();
    } else if (cmd == "join") {
        if (argc < 5) {
            cerr << "join needs bootstrap ip and port\n";
            return 1;
        }
        NodeInfo boot;
        boot.ip = argv[3];
        boot.port = stoi(argv[4]);
        node.join(boot);
    } else {
        cerr << "Unknown command\n";
        return 1;
    }

    cout << "Node " << id << " running. Stop with: pkill chord_node\n";
    while (node.running) {
        this_thread::sleep_for(seconds(10));
    }
    return 0;
}
