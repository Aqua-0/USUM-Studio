#pragma once
#include <memory>
struct SDL_Window;
namespace studio {
class SequenceEditor {
    struct State;
    std::unique_ptr<State> state;

  public:
    SequenceEditor();
    ~SequenceEditor();
    void menu();
    int take_effect_request();
    void update(SDL_Window *window, bool model_workspace);
};
}
