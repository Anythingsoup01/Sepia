#pragma once

#include "Ferret/Core/Event/Event.h"
#include "Ferret/Core/Event/KeyEvent.h"
#include "Ferret/Layer/Layer.h"

namespace Ferret
{
    class DocumentViewerLayer : public Layer
    {
    public:
        // OnDetach can be overridden too.
        virtual void OnAttach() override;
        virtual void OnUpdate(float deltaTime) override;
        virtual void OnUIRender() override;
        virtual void OnEvent(Event& event) override;

        bool OnKeyPressedEvent(KeyPressedEvent& e);

        static void LogExample();
    private:
        float m_DeltaTime = 0.0f;
        bool m_ShowDemo = true;
    };
}
