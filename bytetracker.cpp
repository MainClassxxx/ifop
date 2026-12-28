#include "bytetracker.h"
#include <opencv2/core.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numeric>
#include <memory>
#include <set>
#include <vector>

namespace {

using Vec8f = cv::Vec<float, 8>;
using Vec4f = cv::Vec<float, 4>;
using Matx88f = cv::Matx<float, 8, 8>;
using Matx44f = cv::Matx<float, 4, 4>;
using Matx48f = cv::Matx<float, 4, 8>;
using Matx84f = cv::Matx<float, 8, 4>;

float boxIou(const QRectF &a, const QRectF &b)
{
    const float x1 = std::max(float(a.left()), float(b.left()));
    const float y1 = std::max(float(a.top()), float(b.top()));
    const float x2 = std::min(float(a.right()), float(b.right()));
    const float y2 = std::min(float(a.bottom()), float(b.bottom()));
    const float interW = std::max(0.f, x2 - x1);
    const float interH = std::max(0.f, y2 - y1);
    const float inter = interW * interH;
    const float areaA = std::max(0.f, float(a.width())) * std::max(0.f, float(a.height()));
    const float areaB = std::max(0.f, float(b.width())) * std::max(0.f, float(b.height()));
    return inter / (areaA + areaB - inter + 1e-7f);
}

Vec4f tlwhToXyah(const QRectF &tlwh)
{
    const float cx = float(tlwh.x() + tlwh.width() * 0.5);
    const float cy = float(tlwh.y() + tlwh.height() * 0.5);
    const float aspect = tlwh.height() > 1e-6f ? float(tlwh.width() / tlwh.height()) : 0.f;
    return Vec4f(cx, cy, aspect, float(tlwh.height()));
}

Matx88f diagMatx8(const std::array<float, 8> &values)
{
    Matx88f out = Matx88f::zeros();
    for (int i = 0; i < 8; ++i) {
        out(i, i) = values[i] * values[i];
    }
    return out;
}

Matx44f diagMatx4(const std::array<float, 4> &values)
{
    Matx44f out = Matx44f::zeros();
    for (int i = 0; i < 4; ++i) {
        out(i, i) = values[i] * values[i];
    }
    return out;
}

class KalmanFilterXYAH {
public:
    KalmanFilterXYAH()
    {
        motion_mat_ = Matx88f::eye();
        for (int i = 0; i < 4; ++i) {
            motion_mat_(i, 4 + i) = 1.f;
        }
        update_mat_ = Matx48f::zeros();
        for (int i = 0; i < 4; ++i) {
            update_mat_(i, i) = 1.f;
        }
    }

    void initiate(const Vec4f &measurement, Vec8f &mean, Matx88f &covariance) const
    {
        mean = Vec8f(measurement[0], measurement[1], measurement[2], measurement[3], 0, 0, 0, 0);
        covariance = diagMatx8({
            2.f * std_weight_position_ * measurement[3],
            2.f * std_weight_position_ * measurement[3],
            1e-2f,
            2.f * std_weight_position_ * measurement[3],
            10.f * std_weight_velocity_ * measurement[3],
            10.f * std_weight_velocity_ * measurement[3],
            1e-5f,
            10.f * std_weight_velocity_ * measurement[3],
        });
    }

    void predict(const Vec8f &mean, const Matx88f &covariance, Vec8f &predicted_mean, Matx88f &predicted_covariance) const
    {
        const std::array<float, 8> std{
            std_weight_position_ * mean[3],
            std_weight_position_ * mean[3],
            1e-2f,
            std_weight_position_ * mean[3],
            std_weight_velocity_ * mean[3],
            std_weight_velocity_ * mean[3],
            1e-5f,
            std_weight_velocity_ * mean[3],
        };
        const Matx88f motion_cov = diagMatx8(std);
        predicted_mean = motion_mat_ * mean;
        predicted_covariance = motion_mat_ * covariance * motion_mat_.t() + motion_cov;
    }

    void update(const Vec8f &mean, const Matx88f &covariance, const Vec4f &measurement, Vec8f &updated_mean,
                Matx88f &updated_covariance) const
    {
        Vec4f projected_mean;
        Matx44f projected_covariance;
        project(mean, covariance, projected_mean, projected_covariance);
        const Matx84f kalman_gain = covariance * update_mat_.t() * projected_covariance.inv(cv::DECOMP_CHOLESKY);
        const Vec4f innovation = measurement - projected_mean;
        updated_mean = mean + kalman_gain * innovation;
        updated_covariance = covariance - kalman_gain * projected_covariance * kalman_gain.t();
    }

private:
    void project(const Vec8f &mean, const Matx88f &covariance, Vec4f &projected_mean, Matx44f &projected_covariance) const
    {
        projected_mean = update_mat_ * mean;
        projected_covariance = update_mat_ * covariance * update_mat_.t() + diagMatx4({
            std_weight_position_ * mean[3],
            std_weight_position_ * mean[3],
            1e-1f,
            std_weight_position_ * mean[3],
        });
    }

    Matx88f motion_mat_{};
    Matx48f update_mat_{};
    float std_weight_position_ = 1.f / 20.f;
    float std_weight_velocity_ = 1.f / 160.f;
};

enum class TrackState { kNew, kTracked, kLost, kRemoved };

struct AssignmentResult {
    std::vector<std::pair<int, int>> matches;
    std::vector<int> unmatched_rows;
    std::vector<int> unmatched_cols;
};

using CostMatrix = std::vector<std::vector<float>>;

AssignmentResult linearAssignment(const CostMatrix &cost_matrix, int rows, int cols, float thresh)
{
    AssignmentResult result;
    result.unmatched_rows.resize(rows);
    std::iota(result.unmatched_rows.begin(), result.unmatched_rows.end(), 0);
    result.unmatched_cols.resize(cols);
    std::iota(result.unmatched_cols.begin(), result.unmatched_cols.end(), 0);
    if (rows == 0 || cols == 0) {
        return result;
    }

    const bool transposed = rows > cols;
    const int n = transposed ? cols : rows;
    const int m = transposed ? rows : cols;
    const auto get_cost = [&](int row, int col) -> double {
        return static_cast<double>(transposed ? cost_matrix[col][row] : cost_matrix[row][col]);
    };

    std::vector<double> u(n + 1, 0.0);
    std::vector<double> v(m + 1, 0.0);
    std::vector<int> p(m + 1, 0);
    std::vector<int> way(m + 1, 0);

    for (int i = 1; i <= n; ++i) {
        p[0] = i;
        int j0 = 0;
        std::vector<double> minv(m + 1, std::numeric_limits<double>::infinity());
        std::vector<char> used(m + 1, 0);
        do {
            used[j0] = 1;
            const int i0 = p[j0];
            double delta = std::numeric_limits<double>::infinity();
            int j1 = 0;
            for (int j = 1; j <= m; ++j) {
                if (used[j]) {
                    continue;
                }
                const double cur = get_cost(i0 - 1, j - 1) - u[i0] - v[j];
                if (cur < minv[j]) {
                    minv[j] = cur;
                    way[j] = j0;
                }
                if (minv[j] < delta) {
                    delta = minv[j];
                    j1 = j;
                }
            }
            for (int j = 0; j <= m; ++j) {
                if (used[j]) {
                    u[p[j]] += delta;
                    v[j] -= delta;
                } else {
                    minv[j] -= delta;
                }
            }
            j0 = j1;
        } while (p[j0] != 0);

        do {
            const int j1 = way[j0];
            p[j0] = p[j1];
            j0 = j1;
        } while (j0 != 0);
    }

    std::set<int> matched_rows;
    std::set<int> matched_cols;
    for (int j = 1; j <= m; ++j) {
        if (p[j] == 0) {
            continue;
        }
        const int row = p[j] - 1;
        const int col = j - 1;
        const int orig_row = transposed ? col : row;
        const int orig_col = transposed ? row : col;
        if (cost_matrix[orig_row][orig_col] > thresh) {
            continue;
        }
        result.matches.emplace_back(orig_row, orig_col);
        matched_rows.insert(orig_row);
        matched_cols.insert(orig_col);
    }

    result.unmatched_rows.clear();
    for (int i = 0; i < rows; ++i) {
        if (matched_rows.count(i) == 0) {
            result.unmatched_rows.push_back(i);
        }
    }
    result.unmatched_cols.clear();
    for (int i = 0; i < cols; ++i) {
        if (matched_cols.count(i) == 0) {
            result.unmatched_cols.push_back(i);
        }
    }
    return result;
}

class STrack {
public:
    explicit STrack(const Detection &detection)
        : tlwh_(detection.box)
        , score_(detection.confidence)
        , class_id_(detection.classId)
    {
    }

    static void resetId() { next_track_id_ = 0; }

    void predict(const KalmanFilterXYAH &kalman_filter)
    {
        if (!has_kalman_state_) {
            return;
        }
        Vec8f mean_state = mean_;
        if (state_ != TrackState::kTracked) {
            mean_state[7] = 0.f;
        }
        kalman_filter.predict(mean_state, covariance_, mean_, covariance_);
    }

    void activate(const KalmanFilterXYAH &kalman_filter, int frame_id)
    {
        track_id_ = ++next_track_id_;
        kalman_filter.initiate(tlwhToXyah(tlwh_), mean_, covariance_);
        has_kalman_state_ = true;
        tracklet_len_ = 0;
        state_ = TrackState::kTracked;
        if (frame_id == 1) {
            is_activated_ = true;
        }
        frame_id_ = frame_id;
        start_frame_ = frame_id;
    }

    void reActivate(const STrack &new_track, const KalmanFilterXYAH &kalman_filter, int frame_id, bool new_id = false)
    {
        kalman_filter.update(mean_, covariance_, tlwhToXyah(new_track.tlwh_), mean_, covariance_);
        has_kalman_state_ = true;
        tracklet_len_ = 0;
        state_ = TrackState::kTracked;
        is_activated_ = true;
        frame_id_ = frame_id;
        if (new_id) {
            track_id_ = ++next_track_id_;
        }
        score_ = new_track.score_;
        class_id_ = new_track.class_id_;
        tlwh_ = new_track.tlwh();
    }

    void update(const STrack &new_track, const KalmanFilterXYAH &kalman_filter, int frame_id)
    {
        frame_id_ = frame_id;
        ++tracklet_len_;
        kalman_filter.update(mean_, covariance_, tlwhToXyah(new_track.tlwh()), mean_, covariance_);
        has_kalman_state_ = true;
        state_ = TrackState::kTracked;
        is_activated_ = true;
        score_ = new_track.score_;
        class_id_ = new_track.class_id_;
        tlwh_ = new_track.tlwh();
    }

    void markLost() { state_ = TrackState::kLost; }
    void markRemoved() { state_ = TrackState::kRemoved; }

    QRectF tlwh() const
    {
        if (!has_kalman_state_) {
            return tlwh_;
        }
        const float height = std::max(0.f, mean_[3]);
        const float width = std::max(0.f, mean_[2] * height);
        return QRectF(mean_[0] - width * 0.5f, mean_[1] - height * 0.5f, width, height);
    }

    Track toTrack() const
    {
        Track tr;
        tr.id = track_id_;
        tr.box = tlwh();
        tr.confidence = score_;
        tr.classId = class_id_;
        tr.signPoint = tr.box.center();
        return tr;
    }

    bool isActivated() const { return is_activated_; }
    TrackState state() const { return state_; }
    int trackId() const { return track_id_; }
    int frameId() const { return frame_id_; }
    int startFrame() const { return start_frame_; }
    int endFrame() const { return frame_id_; }
    float score() const { return score_; }
    int classId() const { return class_id_; }

private:
    inline static int next_track_id_ = 0;

    QRectF tlwh_{};
    Vec8f mean_{};
    Matx88f covariance_ = Matx88f::eye();
    bool has_kalman_state_ = false;
    bool is_activated_ = false;
    TrackState state_ = TrackState::kNew;
    int track_id_ = 0;
    int tracklet_len_ = 0;
    float score_ = 0.f;
    int class_id_ = 0;
    int frame_id_ = 0;
    int start_frame_ = 0;
};

using TrackPtr = std::shared_ptr<STrack>;
using TrackList = std::vector<TrackPtr>;

TrackList initTracks(const QVector<Detection> &detections)
{
    TrackList tracks;
    tracks.reserve(detections.size());
    for (const Detection &detection : detections) {
        tracks.push_back(std::make_shared<STrack>(detection));
    }
    return tracks;
}

CostMatrix iouDistance(const TrackList &tracks, const TrackList &detections)
{
    CostMatrix distances(tracks.size(), std::vector<float>(detections.size(), 1.f));
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        for (std::size_t j = 0; j < detections.size(); ++j) {
            distances[i][j] = 1.f - boxIou(tracks[i]->tlwh(), detections[j]->tlwh());
        }
    }
    return distances;
}

CostMatrix fuseScore(const CostMatrix &cost_matrix, const TrackList &detections)
{
    CostMatrix fused = cost_matrix;
    for (std::size_t i = 0; i < cost_matrix.size(); ++i) {
        for (std::size_t j = 0; j < cost_matrix[i].size(); ++j) {
            const float iou_similarity = 1.f - cost_matrix[i][j];
            fused[i][j] = 1.f - iou_similarity * detections[j]->score();
        }
    }
    return fused;
}

TrackList jointStracks(const TrackList &first, const TrackList &second)
{
    std::set<int> exists;
    TrackList joined;
    joined.reserve(first.size() + second.size());
    for (const auto &track : first) {
        exists.insert(track->trackId());
        joined.push_back(track);
    }
    for (const auto &track : second) {
        if (exists.insert(track->trackId()).second) {
            joined.push_back(track);
        }
    }
    return joined;
}

TrackList subStracks(const TrackList &first, const TrackList &second)
{
    std::set<int> remove_ids;
    for (const auto &track : second) {
        remove_ids.insert(track->trackId());
    }
    TrackList filtered;
    filtered.reserve(first.size());
    for (const auto &track : first) {
        if (remove_ids.count(track->trackId()) == 0) {
            filtered.push_back(track);
        }
    }
    return filtered;
}

std::pair<TrackList, TrackList> removeDuplicateStracks(const TrackList &tracked, const TrackList &lost)
{
    const CostMatrix distances = iouDistance(tracked, lost);
    std::set<int> dup_tracked;
    std::set<int> dup_lost;
    for (std::size_t i = 0; i < tracked.size(); ++i) {
        for (std::size_t j = 0; j < lost.size(); ++j) {
            if (distances[i][j] >= 0.15f) {
                continue;
            }
            const int tracked_age = tracked[i]->frameId() - tracked[i]->startFrame();
            const int lost_age = lost[j]->frameId() - lost[j]->startFrame();
            if (tracked_age > lost_age) {
                dup_lost.insert(static_cast<int>(j));
            } else {
                dup_tracked.insert(static_cast<int>(i));
            }
        }
    }

    TrackList filtered_tracked;
    TrackList filtered_lost;
    for (std::size_t i = 0; i < tracked.size(); ++i) {
        if (dup_tracked.count(static_cast<int>(i)) == 0) {
            filtered_tracked.push_back(tracked[i]);
        }
    }
    for (std::size_t i = 0; i < lost.size(); ++i) {
        if (dup_lost.count(static_cast<int>(i)) == 0) {
            filtered_lost.push_back(lost[i]);
        }
    }
    return {filtered_tracked, filtered_lost};
}

class ByteTrackerCore {
public:
    explicit ByteTrackerCore(const ByteTrackerConfig &config, float frame_rate)
        : config_(config)
        , max_time_lost_(std::max(1, static_cast<int>(frame_rate / 30.f * static_cast<float>(config.trackBuffer))))
    {
        STrack::resetId();
    }

    void reset()
    {
        frame_id_ = 0;
        tracked_stracks_.clear();
        lost_stracks_.clear();
        removed_stracks_.clear();
        STrack::resetId();
    }

    QVector<Track> update(const QVector<Detection> &detections)
    {
        ++frame_id_;
        TrackList activated_stracks;
        TrackList refind_stracks;
        TrackList lost_stracks;
        TrackList removed_stracks;

        QVector<Detection> detections_high;
        QVector<Detection> detections_second;
        detections_high.reserve(detections.size());
        detections_second.reserve(detections.size());
        for (const Detection &detection : detections) {
            if (detection.confidence >= config_.trackHighThres) {
                detections_high.push_back(detection);
            } else if (detection.confidence > config_.trackLowThres) {
                detections_second.push_back(detection);
            }
        }

        TrackList detections_keep = initTracks(detections_high);
        TrackList unconfirmed;
        TrackList tracked_stracks;
        for (const auto &track : tracked_stracks_) {
            if (!track->isActivated()) {
                unconfirmed.push_back(track);
            } else {
                tracked_stracks.push_back(track);
            }
        }

        TrackList strack_pool = jointStracks(tracked_stracks, lost_stracks_);
        for (const auto &track : strack_pool) {
            track->predict(kalman_filter_);
        }

        AssignmentResult first_assoc = linearAssignment(
            getDists(strack_pool, detections_keep),
            static_cast<int>(strack_pool.size()),
            static_cast<int>(detections_keep.size()),
            config_.matchThres);
        for (const auto &match : first_assoc.matches) {
            const auto &track = strack_pool[match.first];
            const auto &det = detections_keep[match.second];
            if (track->state() == TrackState::kTracked) {
                track->update(*det, kalman_filter_, frame_id_);
                activated_stracks.push_back(track);
            } else {
                track->reActivate(*det, kalman_filter_, frame_id_, false);
                refind_stracks.push_back(track);
            }
        }

        TrackList detections_low = initTracks(detections_second);
        TrackList remaining_tracked;
        for (int index : first_assoc.unmatched_rows) {
            if (strack_pool[index]->state() == TrackState::kTracked) {
                remaining_tracked.push_back(strack_pool[index]);
            }
        }

        AssignmentResult second_assoc = linearAssignment(
            iouDistance(remaining_tracked, detections_low),
            static_cast<int>(remaining_tracked.size()),
            static_cast<int>(detections_low.size()),
            0.5f);
        for (const auto &match : second_assoc.matches) {
            const auto &track = remaining_tracked[match.first];
            const auto &det = detections_low[match.second];
            track->update(*det, kalman_filter_, frame_id_);
            activated_stracks.push_back(track);
        }
        for (int index : second_assoc.unmatched_rows) {
            const auto &track = remaining_tracked[index];
            if (track->state() != TrackState::kLost) {
                track->markLost();
                lost_stracks.push_back(track);
            }
        }

        TrackList remaining_detections;
        remaining_detections.reserve(first_assoc.unmatched_cols.size());
        for (int index : first_assoc.unmatched_cols) {
            remaining_detections.push_back(detections_keep[index]);
        }

        AssignmentResult unconfirmed_assoc = linearAssignment(
            getDists(unconfirmed, remaining_detections),
            static_cast<int>(unconfirmed.size()),
            static_cast<int>(remaining_detections.size()),
            0.7f);
        for (const auto &match : unconfirmed_assoc.matches) {
            unconfirmed[match.first]->update(*remaining_detections[match.second], kalman_filter_, frame_id_);
            activated_stracks.push_back(unconfirmed[match.first]);
        }
        for (int index : unconfirmed_assoc.unmatched_rows) {
            unconfirmed[index]->markRemoved();
            removed_stracks.push_back(unconfirmed[index]);
        }

        for (int index : unconfirmed_assoc.unmatched_cols) {
            const auto &track = remaining_detections[index];
            if (track->score() < config_.newTrackThres) {
                continue;
            }
            track->activate(kalman_filter_, frame_id_);
            activated_stracks.push_back(track);
        }

        for (const auto &track : lost_stracks_) {
            if (frame_id_ - track->endFrame() > max_time_lost_) {
                track->markRemoved();
                removed_stracks.push_back(track);
            }
        }

        TrackList next_tracked;
        next_tracked.reserve(tracked_stracks_.size());
        for (const auto &track : tracked_stracks_) {
            if (track->state() == TrackState::kTracked) {
                next_tracked.push_back(track);
            }
        }
        tracked_stracks_ = jointStracks(next_tracked, activated_stracks);
        tracked_stracks_ = jointStracks(tracked_stracks_, refind_stracks);
        lost_stracks_ = subStracks(lost_stracks_, tracked_stracks_);
        lost_stracks_.insert(lost_stracks_.end(), lost_stracks.begin(), lost_stracks.end());
        lost_stracks_ = subStracks(lost_stracks_, removed_stracks_);

        auto deduped = removeDuplicateStracks(tracked_stracks_, lost_stracks_);
        tracked_stracks_ = std::move(deduped.first);
        lost_stracks_ = std::move(deduped.second);

        removed_stracks_.insert(removed_stracks_.end(), removed_stracks.begin(), removed_stracks.end());
        if (removed_stracks_.size() > 1000) {
            removed_stracks_.erase(removed_stracks_.begin(), removed_stracks_.end() - 1000);
        }

        return activeTracks();
    }

private:
    CostMatrix getDists(const TrackList &tracks, const TrackList &detections) const
    {
        CostMatrix distances = iouDistance(tracks, detections);
        if (config_.fuseScore) {
            distances = fuseScore(distances, detections);
        }
        return distances;
    }

    QVector<Track> activeTracks() const
    {
        QVector<Track> outputs;
        outputs.reserve(static_cast<int>(tracked_stracks_.size()));
        for (const auto &track : tracked_stracks_) {
            if (track->isActivated() && track->state() == TrackState::kTracked) {
                outputs.push_back(track->toTrack());
            }
        }
        return outputs;
    }

    ByteTrackerConfig config_;
    int frame_id_ = 0;
    int max_time_lost_ = 1;
    KalmanFilterXYAH kalman_filter_;
    TrackList tracked_stracks_;
    TrackList lost_stracks_;
    TrackList removed_stracks_;
};

} // namespace

class ByteTracker::Impl
{
public:
    ByteTrackerCore core{ByteTrackerConfig{}, 25.f};
};

ByteTracker::ByteTracker(float frameRate)
    : m_frameRate(frameRate)
    , m_impl(new Impl)
{
    m_impl->core = ByteTrackerCore(m_config, m_frameRate);
}

ByteTracker::~ByteTracker()
{
    delete m_impl;
}

void ByteTracker::setConfig(const ByteTrackerConfig &config)
{
    m_config = config;
    m_impl->core = ByteTrackerCore(m_config, m_frameRate);
}

void ByteTracker::setFrameRate(float fps)
{
    if (fps > 1.f) {
        m_frameRate = fps;
    }
    m_impl->core = ByteTrackerCore(m_config, m_frameRate);
}

void ByteTracker::reset()
{
    m_impl->core = ByteTrackerCore(m_config, m_frameRate);
}

QVector<Track> ByteTracker::update(const QVector<Detection> &detections)
{
    return m_impl->core.update(detections);
}

QVector<Track> ByteTracker::attachTrackIds(const QVector<Detection> &detections, const QVector<Track> &activeTracks)
{
    QVector<Track> visuals;
    visuals.reserve(detections.size());
    for (const Detection &det : detections) {
        Track tr;
        tr.box = det.box;
        tr.confidence = det.confidence;
        tr.classId = det.classId;
        tr.id = 0;
        visuals.push_back(tr);
    }
    if (visuals.isEmpty() || activeTracks.isEmpty()) {
        return visuals;
    }

    QVector<char> used(visuals.size(), 0);
    for (const Track &track : activeTracks) {
        float best_iou = 0.f;
        int best_index = -1;
        for (int i = 0; i < visuals.size(); ++i) {
            if (used[i] || visuals[i].classId != track.classId) {
                continue;
            }
            const float iou = boxIou(visuals[i].box, track.box);
            if (iou > best_iou) {
                best_iou = iou;
                best_index = i;
            }
        }
        if (best_index >= 0 && best_iou >= 0.30f) {
            visuals[best_index].id = track.id;
            used[best_index] = 1;
        }
    }
    return visuals;
}

ByteTrackerConfig ByteTracker::configFromEnvironment(float detectConfThres)
{
    ByteTrackerConfig cfg;
    cfg.trackHighThres = detectConfThres;
    cfg.newTrackThres = detectConfThres;
    return cfg;
}
