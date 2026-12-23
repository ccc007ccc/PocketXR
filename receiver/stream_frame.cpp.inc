// The previous pair stays alive until the renderer has waited on its fence.
// Never reuse an image or a pose across a decoder reconfiguration.
std::array<std::shared_ptr<shard_accumulator::blit_handle>, 3> scenes::stream::common_frame()
{
    if (reset_stereo)
    {
        current_blit_handles.fill(nullptr);
        if (defoveator) defoveator->reset_pipelines();
        reset_stereo = false;
    }
    std::unique_lock lock(frames_mutex);
    return pocketxr::take_stereo(decoders, current_blit_handles, instance.now(), display_time_period.load());
}
