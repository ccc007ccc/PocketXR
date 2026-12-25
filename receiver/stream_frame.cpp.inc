// The previous pair stays alive until the renderer has waited on its fence.
// Never reuse an image or a pose across a decoder reconfiguration.
std::array<std::shared_ptr<shard_accumulator::blit_handle>, 3> scenes::stream::common_frame(XrTime prediction)
{
    if (reset_stereo)
    {
        current_blit_handles.fill(nullptr);
        if (defoveator) defoveator->reset_pipelines();
        reset_stereo = false;
        last_render_cost = 0;
    }
    const auto policy = pocketxr::timing.policy;
    const auto period = display_time_period.load();
    std::unique_lock lock(frames_mutex);
    const auto take = [&] {
        return pocketxr::take_stereo(decoders, current_blit_handles, instance.now(), period,
                                     policy, &pocketxr::timing.burst);
    };
    auto pair = take();
    if (pocketxr::waits_for_pair(policy) && pair[0] && pair[0] == current_blit_handles[0])
    {
        // A lone decoded eye is a reason to expect its mate soon. Never
        // delay input polling on an idle stream or a slow game.
        const auto now = instance.now();
        const auto pending = [&](const auto &image) {
            return image && image->feedback.frame_index > pair[0]->feedback.frame_index &&
                   image->feedback.received_from_decoder >= now - period;
        };
        const auto budget = pocketxr::selection_budget(prediction - now, period, last_render_cost, policy);
        if (budget > 0 && (std::ranges::any_of(decoders[0].latest_frames, pending) ||
                           std::ranges::any_of(decoders[1].latest_frames, pending)))
        {
            pocketxr::timing.waited = true;
            frames_ready.wait_for(lock, std::chrono::nanoseconds(budget), [&] {
                pair = take();
                return pair[0] != current_blit_handles[0];
            });
        }
    }
    return pair;
}
