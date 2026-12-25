// Take one snapshot before deciding whether the previous projection is
// reusable. The quad and the shader must see the same card and fade.
    pocketxr::NotificationOverlay::Payload card;
    float card_alpha = 1;
    if (gui_status == stream_tab::hidden && next_gui_status == stream_tab::hidden)
    {
        auto toast = gui_toast.lock();
        if (toast->has_value()) card = (*toast)->notification;
        if (card)
        {
            const float age = (frame_state.predictedDisplayTime - card->received) * 1.e-9f;
            card_alpha = std::clamp(1.f - (age - card->style.seconds) / constants::stream::fade_duration, 0.f, 1.f);
            if (card_alpha == 0)
            {
                card.reset();
                toast->reset();
                // Do not show the startup shortcut after a short notification.
                gui_status_last_change = 0;
            }
        }
    }
    const bool was_blurred = notification.blurred();
    notification.prepare(*imgui_ctx, card, frame_state.predictedDisplayTime, card_alpha);
    std::array<pocketxr::NotificationBlur, view_count> backdrops{};
    if (notification.blurred())
        for (size_t i = 0; i < view_count; ++i)
            backdrops[i] = notification.backdrop(current_blit_handles[i]->view_info.pose[i], fov[i], extents[i]);
    // Always compare to the last draw so small head movements cannot add up
    // across repeats. Removing the card also requires a clean draw.
    const auto stable_backdrop = [&] {
        return std::equal(backdrops.begin(), backdrops.end(), drawn_backdrops.begin(),
            [](const auto &next, const auto &drawn) { return next.matches(drawn); });
    };
