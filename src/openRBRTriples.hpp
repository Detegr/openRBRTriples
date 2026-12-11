#pragma once

#include "IPlugin.h"
#include <cstdint>
#include <ranges>

class openRBRTriples : public IPlugin {
    IRBRGame* game;

public:
    openRBRTriples(IRBRGame* g);
    ~openRBRTriples(void) { }
    virtual void _placeholder() override { }
    virtual const char* GetName(void) override { return "openRBRTriples"; }
    virtual void DrawFrontEndPage(void) override;
    virtual void DrawResultsUI(void) override { };
    virtual void HandleFrontEndEvents(char txtKeyboard, bool bUp, bool bDown, bool bLeft, bool bRight, bool bSelect) override;
    virtual void TickFrontEndPage(float fTimeDelta) override { }
    virtual void StageStarted(int iMap, const char* ptxtPlayerName, bool bWasFalseStart) override { }
    virtual void HandleResults(float fCheckPoint1, float fCheckPoint2, float fFinishTime, const char* ptxtPlayerName) override { }
    virtual void CheckPoint(float fCheckPointTime, int iCheckPointID, const char* ptxtPlayerName) override { }

    void DrawMenuEntries(const std::ranges::forward_range auto& entries, float rowHeight = 21.0f);
};
