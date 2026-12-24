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
    // Reproject while the head-locked blur moves, then draw one clean frame
    // even when a slow game is repeating the same decoded pair.
