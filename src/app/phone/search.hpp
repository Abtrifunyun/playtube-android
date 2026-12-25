#pragma once

#include <memory>
#include <string>
#include <vector>

#include "app/phone/feed.hpp"
#include "app/phone/phone.hpp"
#include "youtube/search_filters.hpp"

namespace playtube::app::phone {

class SearchPage : public ShellScreen {
public:
    SearchPage(AppSession& session, const std::string& query);
    ~SearchPage() override;
    static SearchPage* current();
    void typed(const std::string& text);
    void submitted(const std::string& text);
    void cancelled();
    bool searched() const { return searched_; }
    void onShow() override;
    void onHide() override;

protected:
    void layout(ui::TextMetrics& metrics) override;

private:
    void edit();
    void search(const std::string& query);
    void fetch();
    void showSuggestions();
    void openFilters();
    void refreshChips();
    void showCorrection(const youtube::VideoPage& page);

    ui::Box* column_;
    ui::Box* bar_;
    ui::Label* field_;
    ui::VScroll* suggestions_;
    ui::Box* suggestionRows_;
    HScroll* chips_;
    Tap* correction_;
    ui::Label* correctionText_;
    Feed* feed_;
    std::string query_;
    std::string typed_;
    std::vector<std::string> offered_;
    youtube::SearchFilters filters_;
    unsigned generation_ = 0;
    bool editing_ = false;
    bool searched_ = false;
};

}  // namespace playtube::app::phone
