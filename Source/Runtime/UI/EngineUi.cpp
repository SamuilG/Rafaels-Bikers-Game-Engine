#pragma execution_character_set("utf-8")

#include "NumericFields.hpp"
#include "EngineUi.hpp"
#include "EditorLayout.hpp"
#include "GameViewportCanvas.hpp"
#include "EditorViewportRouting.hpp"
#include "EditorTransform.hpp"
#include "SceneNumericBaseline.hpp"
#include "EditorGizmoToolbar.hpp"
#include "EditorGizmoGeometry.hpp"
#include "EditorHierarchyPanel.hpp"
#include "EditorTheme.hpp"
#include "GameCameraInspector.hpp"
#include "GamePackageWindow.hpp"
#include "LightInspector.hpp"
#include "MaterialInspector.hpp"
#include "../Scene/CameraSerialization.hpp"
#include "../Scene/LightSerialization.hpp"
#include "../Scene/MaterialSerialization.hpp"
#include "../Scene/PortalShardScene.hpp"
#include "../Scene/PortalShardSerialization.hpp"
#include "../Core/EditorPlayController.hpp"
#include "../Project/SceneSnapshotValidation.hpp"
#include "../Project/SceneDocument.hpp"
#include "../Project/ProjectDescriptor.hpp"
#include "../Project/AssetImport.hpp"
#include "../UserState/CameraController.hpp"
#include "../UserState/EditorState.hpp"
#include "../UserState/RenderSettings.hpp"
#include "../Renderer/RenderUtilities/SkyboxSource.hpp"
#include "../Renderer/RenderUtilities/ViewMode.hpp"

#include <cstdio>
#include <cstdarg>
#include <ctime>
#include <cstdint>
#include <cmath>

#include <iostream>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <filesystem>
#include <unordered_set>
#include <format>
#include <algorithm>
#include <stdexcept>
#include <type_traits>
#include <vector>

#if defined(_WIN32)
#include <Windows.h>
#include <commdlg.h>
#endif

#include <imgui.h>
#include "../../ThirdParty/imgui/ImGuizmo/ImGuizmo.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/matrix_decompose.hpp>

#include "../../ThirdParty/json/json.hpp"

#include "SwitchLanguage.hpp" 
#include "../Renderer/RenderSystem.hpp"
#include "../Scene/SceneManager.hpp" 
#include "../Scene/EditorSceneAdapter.hpp"
#include "../Particle/ParticleSystem.hpp"
#include "../Physics/PhysicsSystem.hpp"
#include "../Renderer/RenderUtilities/light.hpp"

#include "../AudioSystem/AudioSystem.hpp"
#include "VisualUIEditor/UIEditorWindow.hpp"
#ifndef STEER_PLAYER_ONLY
#include "AnimationEditor.hpp"
#endif


namespace fs = std::filesystem;
using json = nlohmann::json;



namespace engine {

#ifndef STEER_PLAYER_ONLY
	namespace {
        bool s_ResetEditorLayout = false;
        std::string s_CurrentDirectory = "Assets";
        char s_NewFolderName[128] = "NewFolder";
        std::string s_CreateFolderError;
        std::optional<std::vector<EditorRecentProject>> s_RecentProjects;
        enum class WorkspaceChange { None, OpenProject, CloseProject, OpenScene, NewScene, SaveSceneAs };

        // Menus close before the modal opens. Hold a copy of the destination,
        // since saving in the modal may replace the host's scene list.
        struct WorkspaceDialog {
            WorkspaceChange action = WorkspaceChange::None;
            std::string target;
            std::string sceneId;
            char name[512]{};
            bool opening = false;

            void Request(WorkspaceChange change, const std::string& destination = {}, const std::string& scene = {}) {
                action = change;
                target = destination;
                sceneId = scene;
                name[0] = '\0';
                opening = true;
            }
        };
        WorkspaceDialog s_WorkspaceDialog;
        GamePackageWindow s_PackageWindow;
        animation_editor::Window s_AnimationEditor;

        const char* SceneName(const EditorProjectActions& project, const std::string& id) {
            for (const auto& entry : project.scenes)
                if (entry.id == id) return entry.name.c_str();
            return id.c_str();
        }

        std::string ChooseProjectFile(const std::string& currentProject) {
#if defined(_WIN32)
            wchar_t filename[32768] = {};
            std::wstring initialDirectory;
            if (!currentProject.empty())
                initialDirectory = fs::absolute(fs::u8path(currentProject)).parent_path().wstring();
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = GetActiveWindow();
            dialog.lpstrTitle = L"Open Steer Engine Project";
            dialog.lpstrFilter = L"Steer Engine Project\0*.steerproject;*.steerproj;*.json\0All Files\0*.*\0\0";
            dialog.lpstrFile = filename;
            dialog.nMaxFile = static_cast<DWORD>(sizeof(filename) / sizeof(filename[0]));
            dialog.lpstrInitialDir = initialDirectory.empty() ? nullptr : initialDirectory.c_str();
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
            if (GetOpenFileNameW(&dialog)) return ProjectPathText(fs::path(filename));
            const DWORD error = CommDlgExtendedError();
            if (error != 0)
                throw std::runtime_error("The project file dialog failed (code " + std::to_string(error) + ").");
            return {}; // User cancellation does not queue any host action.
#else
            throw std::runtime_error("The native project picker is available on Windows. Use Open Example Project on this platform.");
#endif
        }

        std::string ChooseSaveProjectFile(const std::string& currentProject) {
#if defined(_WIN32)
            wchar_t filename[32768] = {};
            const auto suggested = currentProject.empty() ? fs::path(L"Untitled.steerproj") : fs::u8path(currentProject);
            const auto initial = suggested.wstring();
            if (initial.size() >= std::size(filename))
                throw std::runtime_error("The project filename is too long for the file picker.");
            std::copy(initial.begin(), initial.end(), filename);
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = GetActiveWindow();
            dialog.lpstrTitle = L"Save Steer Engine Project As";
            dialog.lpstrFilter = L"Steer Engine Project (*.steerproj)\0*.steerproj\0\0";
            dialog.lpstrDefExt = L"steerproj";
            dialog.lpstrFile = filename;
            dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
            dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | OFN_OVERWRITEPROMPT;
            if (GetSaveFileNameW(&dialog)) return ProjectPathText(fs::path(filename));
            const auto error = CommDlgExtendedError();
            if (error != 0)
                throw std::runtime_error("The project save dialog failed (code " + std::to_string(error) + ").");
            return {};
#else
            throw std::runtime_error("The native Save Project As dialog is available on Windows.");
#endif
        }

#if defined(_WIN32)
        std::vector<fs::path> ChooseAssetFiles(const fs::path& destination) {
            std::vector<wchar_t> filenames(65536);
            const auto initialDirectory = fs::absolute(destination).wstring();
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = GetActiveWindow();
            dialog.lpstrTitle = L"Import files into Assets";
            dialog.lpstrFilter = L"All Files\0*.*\0GLB Models\0*.glb\0Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tga;*.hdr\0Skybox images\0*.hdr;*.png;*.jpg;*.jpeg\0\0";
            dialog.lpstrFile = filenames.data();
            dialog.nMaxFile = static_cast<DWORD>(filenames.size());
            dialog.lpstrInitialDir = initialDirectory.c_str();
            dialog.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&dialog)) {
                const auto error = CommDlgExtendedError();
                if (error != 0)
                    throw std::runtime_error("The asset file dialog failed (code " + std::to_string(error) + ").");
                return {};
            }

            const std::wstring_view first(filenames.data());
            const fs::path base(first);
            const wchar_t* next = filenames.data() + first.size() + 1;
            if (*next == L'\0') return {base};
            std::vector<fs::path> files;
            while (*next != L'\0') {
                const std::wstring_view name(next);
                files.push_back(base / fs::path(name));
                next += name.size() + 1;
            }
            return files;
        }

        void ImportAssetFiles(const fs::path& assetsRoot, const fs::path& destination, EditorState& editor) {
            try {
                const auto files = ChooseAssetFiles(destination);
                if (files.empty()) return;
                std::size_t imported = 0;
                for (const auto& file : files) {
                    try {
                        const auto result = asset_import::ImportFile(file, assetsRoot, destination);
                        EngineUi::LogPrintf("[Assets] Imported %s\n", ProjectPathText(result).c_str());
                        ++imported;
                    } catch (const std::exception& error) {
                        EngineUi::LogPrintf("[Assets] Could not import %s: %s\n", ProjectPathText(file.filename()).c_str(), error.what());
                    }
                }
                const auto failed = files.size() - imported;
                if (imported) UIEditorWindow::InvalidateAssetPathCaches();
                if (failed) {
                    editor.showConsole = true;
                    EngineUi::ShowToast(std::vformat(_SL("Imported {} file(s), {} failed. See Console."), std::make_format_args(imported, failed)));
                } else {
                    EngineUi::ShowToast(std::vformat(_SL("Imported {} file(s)."), std::make_format_args(imported)));
                }
            } catch (const std::exception& error) {
                editor.showConsole = true;
                EngineUi::LogPrintf("[Assets] %s\n", error.what());
                EngineUi::ShowToast(_SL("Asset import failed. See Console."));
            }
        }
#endif

        std::string PanelTitle(const char* label, const char* id) {
            return std::string(_SL(label)) + "###" + id;
        }

        template<class Submit>
        void DrawWorkspaceDialog(EditorProjectActions& project, const Submit& submit) {
            auto& dialog = s_WorkspaceDialog;
            const bool create = dialog.action == WorkspaceChange::NewScene;
            const bool copy = dialog.action == WorkspaceChange::SaveSceneAs;
            const bool needsProject = (create || copy) && project.projectFile.empty();
            const auto title = PanelTitle(create ? "New Scene" : copy ? "Save Scene As" : "Save current scene?",
                "SaveBeforeProjectChange");
            if (dialog.opening) {
                ImGui::OpenPopup(title.c_str());
                dialog.opening = false;
            }
            if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;

            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520.0f);
            bool entered = false;
            if (create || copy) {
                ImGui::TextUnformatted(_SL("Scene name"));
                if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
                ImGui::SetNextItemWidth(420.0f);
                entered = ImGui::InputText("##SceneName", dialog.name, sizeof(dialog.name), ImGuiInputTextFlags_EnterReturnsTrue);
                if (ImGui::IsItemEdited()) project.error.clear();
                if (needsProject)
                    ImGui::TextUnformatted(_SL("Choose a project file first. Your current scene will be saved as Main."));
                if (copy)
                    ImGui::TextUnformatted(_SL("Continue editing a copy. The original scene file stays unchanged."));
            }
            if (dialog.action == WorkspaceChange::OpenScene)
                ImGui::Text(_SL("Open scene  %s"), SceneName(project, dialog.target));
            if (!needsProject && !copy) {
                if (!project.activeScene.empty())
                    ImGui::Text(_SL("Current scene  %s"), SceneName(project, project.activeScene));
                ImGui::TextUnformatted(_SL("Discard loses changes since the last save."));
            }
            if (!project.error.empty()) ImGui::TextColored(ImVec4(0.85f, 0.2f, 0.15f, 1.0f), "%s", project.error.c_str());
            ImGui::PopTextWrapPos();

            const bool validName = !(create || copy) || std::string_view(dialog.name).find_first_not_of(" \t\r\n") != std::string_view::npos;
            ImGui::BeginDisabled(!validName);
            const bool save = ImGui::Button(create ? _SL("Save and Create") : _SL("Save")) || entered;
            bool discard = false;
            if (!needsProject && !copy) {
                ImGui::SameLine();
                discard = ImGui::Button(create ? _SL("Discard and Create") : _SL("Discard"));
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            const bool cancel = ImGui::Button(_SL("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape, false);
            // Keep the input and error visible on failed saves or a cancelled file picker.
            const bool saveCurrent = save && (!copy || needsProject);
            if (cancel || (validName && (save || discard) && submit(saveCurrent))) {
                project.error.clear();
                dialog = {};
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }

        const char* RenderPathLabel(RenderPath path) {
            if (path == RenderPath::PathTracing) return _SL("Path tracing");
            return path == RenderPath::Deferred ? _SL("Deferred") : _SL("Forward");
        }

        bool IsSceneDiagnosticActive(const EditorState& editor) {
            return editor_viewport::ActiveRenderMode(editor, editor_viewport::RenderGameViewport(editor)) != view_mode::Default;
        }

        void SelectRenderPath(RenderSettings& render, EditorState& editor, RenderPath path) {
            render.path = path;
            if (path == RenderPath::PathTracing) editor.showRenderSettings = true;
            if (IsSceneDiagnosticActive(editor)) editor.renderMode = view_mode::Default;
        }

		glm::vec3 NormalizeOrFallback(const glm::vec3& value, const glm::vec3& fallback) {
			float length = glm::length(value);
			if (length <= 0.0001f) {
				return fallback;
			}
			return value / length;
		}
		std::string ToLowerCopy(std::string value) { //Normalize extensions for case-insensitive asset checks.
			std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
				return static_cast<char>(std::tolower(ch));
				});
			return value;
		}

		std::string ToUpperCopy(std::string value) { //Build readable labels for assets without thumbnails.
			std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
				return static_cast<char>(std::toupper(ch));
				});
			return value;
		}

		std::string NormalizeAssetBrowserPath(const fs::path& path) { //Keep browser paths in stable Assets/... form.
			return ProjectPathText(path.lexically_normal());
		}

		bool IsModelAssetPath(const fs::path& path) { //Preserve drag-and-drop for model assets.
			const std::string ext = ToLowerCopy(ProjectPathText(path.extension()));
			return ext == ".glb";
		}

		bool IsTextureAssetPath(const fs::path& path) { //Detect texture assets for thumbnail previews.
			const std::string ext = ToLowerCopy(ProjectPathText(path.extension()));
			return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".tga";
		}

		glm::mat4 BuildDroppedModelTransform(const char* assetPath, const glm::vec3& worldPosition) {
			glm::mat4 transform = glm::translate(glm::mat4(1.0f), worldPosition);
			if (assetPath && strstr(assetPath, "Car")) {
				transform = glm::scale(transform, glm::vec3(0.1f));
			}
			else if (assetPath && strstr(assetPath, "Helicopter")) {
				transform = glm::scale(transform, glm::vec3(0.3f));
			}
			return transform;
		}

		bool TryBuildViewportDropTransform(
			const ImVec2& mousePos,
			const ImVec2& viewportPos,
			const ImVec2& viewportSize,
			SceneManager* sceneManager,
			const glm::mat4& view,
			const glm::mat4& proj,
			const char* assetPath,
			glm::mat4& outTransform) {
			if (!assetPath || viewportSize.x <= 1.0f || viewportSize.y <= 1.0f) {
				return false;
			}

			const float localX = mousePos.x - viewportPos.x;
			const float localY = mousePos.y - viewportPos.y;
			const auto ndc = editor_viewport::CanvasNdc({localX, localY}, viewportSize);

			const glm::mat4 invProjView = glm::inverse(proj * view);
			glm::vec4 nearP = invProjView * glm::vec4(ndc, 0.0f, 1.0f);
			glm::vec4 farP = invProjView * glm::vec4(ndc, 1.0f, 1.0f);
			if (std::abs(nearP.w) <= 0.0001f || std::abs(farP.w) <= 0.0001f) {
				return false;
			}

			nearP /= nearP.w;
			farP /= farP.w;

			const glm::vec3 rayOrigin = glm::vec3(nearP);
			const glm::vec3 rayDir = glm::normalize(glm::vec3(farP - nearP));

			glm::vec3 targetPos = rayOrigin + rayDir * 15.0f;
			if (sceneManager) {
				if (PhysicsSystem* physics = sceneManager->get_physics_system()) {
					glm::vec3 hitPoint(0.0f);
					if (physics->cast_ray_hit_point(rayOrigin, rayDir, 1000.0f, hitPoint)) {
						targetPos = hitPoint;
					}
				}
			}

			if (std::abs(rayDir.y) > 0.0001f) {
				const float t = -rayOrigin.y / rayDir.y;
				if (t > 0.0f) {
					const glm::vec3 planeHit = rayOrigin + rayDir * t;
					if (!sceneManager || planeHit.y > targetPos.y || targetPos.y < 0.0f) {
						targetPos = planeHit;
					}
				}
			}

			targetPos.y = std::max(targetPos.y, 0.0f);
			outTransform = BuildDroppedModelTransform(assetPath, targetPos);
			return true;
		}

		flecs::entity SpawnDroppedModel(
			RenderSystem* renderSys,
			SceneManager* sceneManager,
			const char* assetPath,
			const glm::mat4& transform) {
			if (!renderSys || !sceneManager || !assetPath) {
				return flecs::entity::null();
			}

            flecs::entity first;
            try {
                first = sceneManager->LoadModel(renderSys, assetPath, ModelPhysicsType::Static, 0.0f, transform);
            } catch (const std::exception& error) {
                EngineUi::LogPrintf("[Assets] Could not place %s: %s\n", assetPath, error.what());
                return flecs::entity::null();
            }
            if (!IsEntityAlive(first)) return first;
            EditorSceneAdapter importer(sceneManager);
            const auto root = importer.GroupImportedModel(first.id(), &transform);
            return IsEntityAlive(root) ? root : first;
		}

		bool IsFontAssetPath(const fs::path& path) { //Detect font assets so Assets/Fonts is represented clearly.
			const std::string ext = ToLowerCopy(ProjectPathText(path.extension()));
			return ext == ".ttf" || ext == ".otf" || ext == ".ttc";
		}

		bool IsSameOrChildPath(const std::string& parentPath, const std::string& childPath) { //Auto-open the active branch in the folder tree.
			if (childPath == parentPath) {
				return true;
			}
			if (childPath.size() <= parentPath.size()) {
				return false;
			}
			return childPath.rfind(parentPath + "/", 0) == 0;
		}

		std::vector<fs::path> CollectChildDirectories(const fs::path& directory) { //Collect only subfolders for the left tree panel.
			std::vector<fs::path> childDirectories;
			std::error_code ec;
			for (const auto& entry : fs::directory_iterator(directory, ec)) {
				if (ec) {
					break;
				}
				if (entry.is_directory()) {
					childDirectories.push_back(entry.path());
				}
			}
			std::sort(childDirectories.begin(), childDirectories.end(), [](const fs::path& lhs, const fs::path& rhs) {
				return ToLowerCopy(ProjectPathText(lhs.filename())) < ToLowerCopy(ProjectPathText(rhs.filename()));
				});
			return childDirectories;
		}

		std::string GetAssetTileLabel(const fs::path& path) { //Show a fallback type label when no thumbnail exists.
			if (path.has_filename() && path.filename() == "..") {
				return "UP";
			}
			if (fs::is_directory(path)) {
				return "FOLDER";
			}
			if (IsModelAssetPath(path)) {
				return "MODEL";
			}
			if (IsTextureAssetPath(path)) {
				return "TEXTURE";
			}
			if (IsFontAssetPath(path)) {
				return "FONT";
			}

			std::string ext = ProjectPathText(path.extension());
			if (ext.empty()) {
				return "FILE";
			}

			ext = ToUpperCopy(ext.substr(1));
			if (ext.size() > 6) {
				ext = ext.substr(0, 6);
			}
			return ext;
		}

		bool TryCreateAssetFolder(const fs::path& parentDirectory, const char* folderName, std::string& createdPath, std::string& errorMessage) { //Allow creating new folders in the current browser directory.
			createdPath.clear();
			errorMessage.clear();

			std::string newFolderName = folderName ? folderName : "";
			const std::size_t firstNonWhitespace = newFolderName.find_first_not_of(" \t\r\n");
			if (firstNonWhitespace == std::string::npos) {
				errorMessage = "Folder name cannot be empty.";
				return false;
			}
			newFolderName.erase(0, firstNonWhitespace);
			newFolderName.erase(newFolderName.find_last_not_of(" \t\r\n") + 1);

			if (newFolderName.empty()) {
				errorMessage = "Folder name cannot be empty.";
				return false;
			}

			if (newFolderName.find_first_of("\\/:*?\"<>|") != std::string::npos) {
				errorMessage = "Folder name contains invalid characters.";
				return false;
			}

			const fs::path targetDirectory = parentDirectory / fs::u8path(newFolderName);
			if (fs::exists(targetDirectory)) {
				errorMessage = "Folder already exists.";
				return false;
			}

			std::error_code ec;
			if (!fs::create_directory(targetDirectory, ec)) {
				errorMessage = ec ? ec.message() : "Failed to create folder.";
				return false;
			}

			createdPath = NormalizeAssetBrowserPath(targetDirectory);
			return true;
		}

		void DrawAssetDirectoryTreeNode(const fs::path& directory, std::string& currentDirectory) { //Render the Assets folder hierarchy in the left tree.
			const std::string directoryPath = NormalizeAssetBrowserPath(directory);
			const std::vector<fs::path> childDirectories = CollectChildDirectories(directory);

			ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
			if (currentDirectory == directoryPath) {
				flags |= ImGuiTreeNodeFlags_Selected;
			}
			if (childDirectories.empty()) {
				flags |= ImGuiTreeNodeFlags_Leaf;
			}
			if (directoryPath == "Assets" || IsSameOrChildPath(directoryPath, currentDirectory)) {
				flags |= ImGuiTreeNodeFlags_DefaultOpen;
			}

			const std::string displayName = directory.filename().empty() ? directoryPath : ProjectPathText(directory.filename());
			const bool opened = ImGui::TreeNodeEx(directoryPath.c_str(), flags, "%s", displayName.c_str());
			if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
				currentDirectory = directoryPath;
			}

			if (opened) {
				for (const auto& childDirectory : childDirectories) {
					DrawAssetDirectoryTreeNode(childDirectory, currentDirectory);
				}
				ImGui::TreePop();
			}
		}

	}


	// ========== console system 内置控制台系统==========
	struct EngineConsole {
		std::vector<std::string> Items;// 存放日志数据//store log data
		bool ScrollToBottom = true;// 控制自动滚动//control auto-scroll

		void Draw(const char* title, bool* p_open = nullptr) {
			if (p_open && !*p_open) return;
			if (!ImGui::Begin(title, p_open)) { ImGui::End(); return; }

			// 清空日志按钮//Clear logs button
			if (ImGui::Button("Clear Logs")) {
				Items.clear();
			}
			ImGui::Separator();

			for (const auto& item : Items) {
				if (item.find("[Error]") != std::string::npos) {
					ImGui::TextColored(editor_theme::Color(editor_theme::kError), "%s", item.c_str());
				}
				else if (item.find("[Warning]") != std::string::npos) {
					ImGui::TextColored(editor_theme::Color(editor_theme::kWarning), "%s", item.c_str());
				}
				else {
					ImGui::TextUnformatted(item.c_str());
				}
			}
			if (ScrollToBottom && ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
				ImGui::SetScrollHereY(1.0f);
			}
			ScrollToBottom = false;
			ImGui::End();
		}
	};

	static EngineConsole s_Console; // 全局控制台实例
#endif

	//============push log message to console and backend output system 将日志消息推送到控制台和后台输出系统===========
	void EngineUi::PushLogMessage(const std::string& msg) {
#ifndef STEER_PLAYER_ONLY
		std::string cleanMsg = msg;

		if (!cleanMsg.empty() && cleanMsg.back() == '\n') {
			cleanMsg.pop_back();
		}

		s_Console.Items.push_back(cleanMsg);
		s_Console.ScrollToBottom = true;
#endif

		// 同时输出到标准控制台输出//Also output to standard output (console)
		std::cout << msg;
		if (msg.empty() || msg.back() != '\n') std::cout << "\n";
	}

	// printf
	void EngineUi::LogPrintf(const char* fmt, ...) {
		char buf[2048];
		va_list args;
		va_start(args, fmt);
		vsnprintf(buf, IM_ARRAYSIZE(buf), fmt, args);
		va_end(args);

		PushLogMessage(std::string(buf));
	}



	// 四舍五入(保留 5位小数)//Round to a specific number of decimal places (default 5)
	inline double RoundFloat(float value, int decimals = 5) {
		double multiplier = std::pow(10.0, decimals);
		// 先把传入的 float 转成 double 再进行乘除运算
		return std::round(static_cast<double>(value) * multiplier) / multiplier;
	}


	//写入 JSON // Write to JSON
	inline json Vec3ToJson(const glm::vec3& v) {
		return { RoundFloat(v.x), RoundFloat(v.y), RoundFloat(v.z) };
	}
	inline json Vec4ToJson(const glm::vec4& v) {
		return { RoundFloat(v.x), RoundFloat(v.y), RoundFloat(v.z), RoundFloat(v.w) };
	}

	// 读取 JSON// Read from JSON
	inline glm::vec3 JsonToVec3(const json& j) {
		return glm::vec3(j[0].get<float>(), j[1].get<float>(), j[2].get<float>());
	}
	inline glm::vec4 JsonToVec4(const json& j) {
		return glm::vec4(j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>());
	}

	// ========== Toast system UI提示消息系统==========
	//Toast 变量//variables for Toast system
	static float s_ToastTimer = 0.0f;
	static std::string s_ToastMessage = "";
	static const float TOAST_DURATION = 2.0f;

	//Toast 函数实现
	void EngineUi::ShowToast(const std::string& message) {
		s_ToastMessage = message;
		s_ToastTimer = TOAST_DURATION;
	}

	void EngineUi::DrawToast(float dt) {
		if (s_ToastTimer <= 0.0f) return;

		s_ToastTimer -= dt; // 倒计时// Countdown

		// 计算平滑的 Alpha//Calculate smooth alpha for fade in/out
		float alpha = 1.0f;
		if (s_ToastTimer > TOAST_DURATION - 0.2f) {
			// 前 0.2 秒淡入//Fade in during the first 0.2 seconds
			alpha = (TOAST_DURATION - s_ToastTimer) / 0.2f;
		}
		else if (s_ToastTimer < 0.5f) {
			// 最后 0.5 秒淡出//Fade out during the last 0.5 seconds
			alpha = s_ToastTimer / 0.5f;
		}

		ImGuiIO& io = ImGui::GetIO();

		//屏幕正下方距离底部 80 像素的位置// Position at the bottom center of the screen, 80 pixels above the bottom edge
		ImVec2 windowPos(io.DisplaySize.x * 0.5f, io.DisplaySize.y - 80.0f);

		// 设置位置居中// Set the position to be centered on the specified point
		ImGui::SetNextWindowPos(windowPos, ImGuiCond_Always, ImVec2(0.5f, 0.5f));

		// 设置窗口的背景透明度// Set the window background alpha
		ImGui::SetNextWindowBgAlpha(alpha * 0.8f);

		// 去除所有边框、标题栏、交互// Remove all decorations, title bar, and interaction
		ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
			ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
			ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;

		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, ImGui::GetStyle().WindowRounding);
		ImVec4 toastText = ImGui::GetStyleColorVec4(ImGuiCol_Text);
		toastText.w *= std::clamp(alpha, 0.0f, 1.0f);
		ImGui::PushStyleColor(ImGuiCol_Text, toastText);

		if (ImGui::Begin("ToastWindow", nullptr, flags)) {
			ImGui::Text("  %s  ", s_ToastMessage.c_str());
		}
		ImGui::End();

		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
	}


#ifndef STEER_PLAYER_ONLY


	// ========== project save&load==========
	bool EngineUi::SaveProject(SceneManager* sceneManager, RenderSystem* renderSys, const std::string& filepath) {
		json root;


		//保存实体变换矩阵//Save entity transforms
		json entitiesArray = json::array();
		if (sceneManager) {
			auto& world = sceneManager->get_world();
            std::unordered_set<std::string> emitterAncestors;
            world.each([&](flecs::entity entity, const PortalShardEmitter&) {
                AddPortalShardAuthoringPath(emitterAncestors, entity.path().c_str());
            });
			world.each([&](flecs::entity e, const LocalTransform& lt) {
				std::string name = e.name().length() > 0 ? e.name().c_str() : "";

				if (!name.empty() && name != "Preview_Object") {
					json entityJson;
                    entityJson["Name"] = e.path().c_str();

					//用于接收拆解结果的变量
					glm::vec3 scale;
					glm::quat rotation;
					glm::vec3 translation;
					glm::vec3 skew;
					glm::vec4 perspective;

					//拆解矩阵// Decompose the matrix into TRS components
                    const bool isCamera = e.has<GameCameraComponent>();
                    const glm::mat4& savedTransform = isCamera ? e.get<GameCameraComponent>().freeTransform : lt.matrix;
					glm::decompose(savedTransform, scale, rotation, translation, skew, perspective);
                    if (isCamera) {
                        scale = glm::vec3(1.0f);
                        entityJson["Camera"] = SerializeCameraSettings(e.get<GameCameraComponent>().settings);
                    }
                    if (e.has<LightComponent>()) {
                        entityJson["Light"] = SerializeLight(e.get<LightComponent>());
                        entityJson["Visible"] = e.get<EntityStatus>().should_render;
                    }
                    if (e.has<MaterialComponent>()) {
                        if (const auto& instance = e.get<MaterialComponent>().instance)
                            entityJson["MaterialInstance"] = SerializeMaterialInstance(*instance);
                    }
                    if (e.has<PortalShardEmitter>())
                        entityJson["PortalShardEffect"] = SerializePortalShardEmitter(e.get<PortalShardEmitter>());
                    if (e.has<EntityStatus>() && (scene_hierarchy::IsGroup(e) || emitterAncestors.contains(e.path().c_str())))
                        entityJson["Visible"] = e.get<EntityStatus>().should_render;

					// To度数// Convert quaternion to Euler angles in degrees for better readability
					glm::vec3 eulerRotation = glm::degrees(glm::eulerAngles(rotation));

					//存入 JSON//Store in JSON
					entityJson["Position"] = Vec3ToJson(translation);
					entityJson["Rotation"] = Vec3ToJson(eulerRotation);
					entityJson["Scale"] = Vec3ToJson(scale);

					entitiesArray.push_back(entityJson);
				}
				});
		}
		root["Entities"] = entitiesArray;
        root["PortalShardEffectsAuthored"] = true;


		//保存粒子系统 save Particle Systems
		json particlesArray = json::array();
		if (renderSys) {
			auto& particles = renderSys->GetParticles();
			for (size_t i = 0; i < particles.size(); ++i) {
				auto& ps = particles[i];
				const auto& config = ps->config;

				json pJson;
				pJson["Name"] = config.name;
				pJson["Shape"] = (int)ps->getEmitterShape();
				pJson["EmitterPos"] = Vec3ToJson(config.emitterPos);
				pJson["Gravity"] = Vec3ToJson(config.gravity);

				pJson["LifeMin"] = config.lifeMin;
				pJson["LifeMax"] = config.lifeMax;
				pJson["SpeedMin"] = config.speedMin;
				pJson["SpeedMax"] = config.speedMax;
				pJson["SizeMin"] = config.sizeMin;
				pJson["SizeMax"] = config.sizeMax;

				pJson["StartColor"] = Vec4ToJson(config.startColor);
				pJson["EndColor"] = Vec4ToJson(config.endColor);

				pJson["ConeSpread"] = config.coneSpread;
				pJson["SphereRadius"] = config.sphereRadius;
				pJson["UseTexture"] = config.useTexture;
				pJson["AnimateAtlas"] = config.animateAtlas;
				pJson["AtlasCols"] = config.atlasCols;
				pJson["AtlasRows"] = config.atlasRows;

				pJson["MaxParticles"] = ps->count();

				particlesArray.push_back(pJson);
			}
		}
		root["Particles"] = particlesArray;
        if (renderSys) root[kSceneRenderSettings] = SerializeRenderSettings(renderSys->GetSaveRenderSettings());


		// 写入文件// Write to file
        const auto path = fs::u8path(filepath);
        const auto parentDirectory = path.parent_path();
        if (!parentDirectory.empty()) fs::create_directories(parentDirectory);
		std::ofstream file(path);
		if (file.is_open()) {
			file << root.dump(4);
			file.close();
			if (!file) return false;
            scene_numeric_baseline::Capture(sceneManager, renderSys);
            numeric_edit::Checkpoint(numeric_edit::Domain::Scene);
            LogPrintf("Scene snapshot saved to %s\n", filepath.c_str());
            return true;
		}
		else {
			LogPrintf("[Error] Could not open %s for saving.\n", filepath.c_str());
            return false;
		}
	}

#endif
	bool EngineUi::LoadProject(SceneManager* sceneManager, RenderSystem* renderSys, const std::string& filepath,
        bool restoreRenderSettings) {
		std::ifstream file(fs::u8path(filepath));
		if (!file.is_open()) {
			LogPrintf("[Serialization] No save file found at %s\n", filepath.c_str());
			return false;
		}

		json root;
        std::optional<RenderSettings> settings;
		try {
			file >> root;
            ValidateSceneSnapshot(root);
            if (renderSys && restoreRenderSettings) settings = ReadSceneRenderSettings(root);
		}
		catch (const std::exception& e) {
			LogPrintf("[Error] Invalid scene snapshot %s: %s\n", filepath.c_str(), e.what());
			return false;
		}

		//读取并应用实体// Read and apply entities

		if (sceneManager && root.contains("Entities")) {
			auto& world = sceneManager->get_world();
            std::unordered_set<std::string> emitterPaths;
            std::unordered_set<std::string> emitterAncestors;
            for (const auto& entityJson : root["Entities"]) {
                if (!entityJson.contains("PortalShardEffect")) continue;
                const std::string path = entityJson["Name"].get<std::string>();
                emitterPaths.insert(path);
                AddPortalShardAuthoringPath(emitterAncestors, path);
            }
            if (root.value("PortalShardEffectsAuthored", false))
                RemoveMissingPortalShardEffects(*sceneManager, emitterPaths);
			for (const auto& entityJson : root["Entities"]) {
				std::string name = entityJson["Name"].get<std::string>();
				flecs::entity e = world.lookup(name.c_str());
                if (!IsEntityAlive(e) && entityJson.contains("Light")) {
                    const auto light = DeserializeLight(entityJson["Light"]);
                    e = sceneManager->create_light_entity(name.c_str(), light.type, light.color, light.intensity,
                        glm::mat4(1), light.range, light.direction, light.innerCutOff, light.outerCutOff);
                }
                if (emitterAncestors.contains(name)) {
                    if (!IsEntityAlive(e)) e = world.entity(name.c_str());
                    if (!e.has<LocalTransform>())
                        e.set<LocalTransform>({glm::mat4(1)}).set<WorldTransform>({glm::mat4(1)})
                            .set<EntityStatus>({true, false});
                }

				if (IsEntityAlive(e) && e.has<LocalTransform>()) {
					//读取TRS// Read TRS components
					glm::vec3 pos = JsonToVec3(entityJson["Position"]);
					glm::vec3 eulerRot = JsonToVec3(entityJson["Rotation"]);
					glm::vec3 scale = JsonToVec3(entityJson["Scale"]);

					glm::mat4 reconstructedMat(1.0f);
					reconstructedMat = glm::translate(reconstructedMat, pos);

					reconstructedMat *= glm::mat4_cast(glm::quat(glm::radians(eulerRot)));
					reconstructedMat = glm::scale(reconstructedMat, scale);

                    if (entityJson.contains("Light")) {
                        e.set<LightComponent>(DeserializeLight(entityJson["Light"]));
                        if (entityJson.contains("Visible")) e.set<EntityStatus>({entityJson["Visible"].get<bool>(), false});
                    }
                    if (e.has<MaterialComponent>() &&
                        (entityJson.contains("MaterialInstance") || e.get<MaterialComponent>().instance)) {
                        // Loading over an edited world also restores meshes with no overrides.
                        auto& instance = e.get_mut<MaterialComponent>().instance;
                        if (entityJson.contains("MaterialInstance"))
                            instance = DeserializeMaterialInstance(entityJson["MaterialInstance"]);
                        else instance.reset();
                        e.modified<MaterialComponent>();
                    }
                    if (entityJson.contains("PortalShardEffect"))
                        e.set<PortalShardEmitter>(DeserializePortalShardEmitter(entityJson["PortalShardEffect"]));
                    if (entityJson.contains("Visible") && (scene_hierarchy::IsGroup(e) || emitterAncestors.contains(name))) {
                        auto status = e.has<EntityStatus>() ? e.get<EntityStatus>() : EntityStatus{true, false};
                        status.should_render = entityJson["Visible"].get<bool>();
                        e.set<EntityStatus>(status);
                    }
                    if (e.has<GameCameraComponent>()) {
                        if (!entityJson.contains("Camera")) continue;
                        auto& camera = e.get_mut<GameCameraComponent>();
                        camera.settings = DeserializeCameraSettings(entityJson["Camera"]);
                        camera.freeTransform = reconstructedMat;
                        camera.settingsDirty = true;
                        e.modified<GameCameraComponent>();
                    }

                    // A snapshot stores local TRS. Apply grouped transforms through the
                    // editor path so child colliders inherit the final world pose and scale
                    // regardless of whether the parent or its children load first.
                    if (scene_hierarchy::IsGroup(e) || (e.has<PhysicsBody>() &&
                        (IsEntityAlive(e.parent()) || (sceneManager->get_physics_system() &&
                         sceneManager->get_physics_system()->is_static_block(e.get<PhysicsBody>().bodyID))))) {
                        if (!EditorSceneAdapter(sceneManager).SetTransform(e.id(), reconstructedMat)) {
                            LogPrintf("[Error] Could not restore grouped transform: %s\n", name.c_str());
                            return false;
                        }
                        continue;
                    }
					e.set<LocalTransform>({reconstructedMat});

					//update physics 
					if (e.has<PhysicsBody>()) {
						auto pb = e.get<PhysicsBody>();
						auto* physics = sceneManager->get_physics_system();
						if (physics) {
							physics->set_body_transform(pb.bodyID, reconstructedMat);
						}
					}
				}
			}
		}


		// read粒子系统 (Particles)
		if (renderSys && root.contains("Particles")) {
			const auto& particlesJson = root["Particles"];
			auto& particles = renderSys->GetParticles();


			for (size_t i = 0; i < particlesJson.size(); ++i) {

				if (i >= particles.size()) {
					renderSys->AddParticleGroup();
				}

				const auto& pJson = particlesJson[i];
				auto& ps = particles[i];
				auto& config = ps->config;


				if (pJson.contains("Name")) {
					std::string n = pJson["Name"].get<std::string>();
					snprintf(config.name, sizeof(config.name), "%s", n.c_str());
				}
				if (pJson.contains("Shape")) ps->setEmitterShape((EmitterShape)pJson["Shape"].get<int>());
				if (pJson.contains("EmitterPos")) config.emitterPos = JsonToVec3(pJson["EmitterPos"]);
				if (pJson.contains("Gravity")) config.gravity = JsonToVec3(pJson["Gravity"]);

				if (pJson.contains("LifeMin")) config.lifeMin = pJson["LifeMin"].get<float>();
				if (pJson.contains("LifeMax")) config.lifeMax = pJson["LifeMax"].get<float>();
				if (pJson.contains("SpeedMin")) config.speedMin = pJson["SpeedMin"].get<float>();
				if (pJson.contains("SpeedMax")) config.speedMax = pJson["SpeedMax"].get<float>();
				if (pJson.contains("SizeMin")) config.sizeMin = pJson["SizeMin"].get<float>();
				if (pJson.contains("SizeMax")) config.sizeMax = pJson["SizeMax"].get<float>();

				if (pJson.contains("StartColor")) config.startColor = JsonToVec4(pJson["StartColor"]);
				if (pJson.contains("EndColor")) config.endColor = JsonToVec4(pJson["EndColor"]);

				if (pJson.contains("ConeSpread")) config.coneSpread = pJson["ConeSpread"].get<float>();
				if (pJson.contains("SphereRadius")) config.sphereRadius = pJson["SphereRadius"].get<float>();
				if (pJson.contains("UseTexture")) config.useTexture = pJson["UseTexture"].get<int>();
				if (pJson.contains("AnimateAtlas")) config.animateAtlas = pJson["AnimateAtlas"].get<bool>();

				if (pJson.contains("MaxParticles")) {
					uint32_t savedMax = pJson["MaxParticles"].get<uint32_t>();
					if (savedMax != ps->count()) {
						renderSys->ResizeParticleGroup(i, savedMax);
					}
				}
			}
		}

        if (settings) renderSys->SetRenderSettings(*settings);
#ifndef STEER_PLAYER_ONLY
        numeric_edit::Reset(numeric_edit::Domain::Scene);
        scene_numeric_baseline::Capture(sceneManager, renderSys);
#endif
		LogPrintf("Scene snapshot loaded from %s\n", filepath.c_str());
        return true;
	}



	// ========== Scene Viewport 场景视口==========
	static ImVec2 s_SceneViewportSize = ImVec2(1280.0f, 720.0f); // 默认尺寸
	static ImVec2 s_SceneViewportPos = ImVec2(0.0f, 0.0f);//默认位置
	static VkExtent2D s_SceneViewportPixelExtent{};
	static ImDrawList* s_SceneViewportDrawList = nullptr;
    static ImVec2 s_GameViewportSize = ImVec2(1280.0f, 720.0f);
    static ImVec2 s_GameViewportPos = ImVec2(0.0f, 0.0f);
    static VkExtent2D s_GameViewportPixelExtent{};
    static ImDrawList* s_GameViewportDrawList = nullptr;
    static bool s_GameViewportVisible = false;
    ImVec2 EngineUi::GetGameViewportSize() { return s_GameViewportSize; }
    VkExtent2D EngineUi::GetGameViewportPixelExtent() { return s_GameViewportPixelExtent; }
    ImVec2 EngineUi::GetGameViewportPos() { return s_GameViewportPos; }
    ImDrawList* EngineUi::GetGameViewportDrawList() { return s_GameViewportDrawList; }
    bool EngineUi::IsGameViewportVisible() { return s_GameViewportVisible; }

#ifndef STEER_PLAYER_ONLY
    void EngineUi::DrawGameViewport(VkDescriptorSet gameTexId, EditorState& editor, bool playing, bool paused, bool freeCameraPreview) {
        editor.isGameViewportHovered = false;
        editor.isGameViewportFocused = false;
        editor.isGameViewportVisible = false;
        s_GameViewportVisible = false;
        s_GameViewportDrawList = nullptr;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.0f, 0.0f, 0.0f, 1.0f));
        if (editor.focusGameViewport) {
            ImGui::SetNextWindowFocus();
            editor.focusGameViewport = false;
        }
        if (ImGui::Begin(editor_layout::kGameViewport)) {
            const auto canvas = editor_viewport::ComputeGameCanvas(ImGui::GetContentRegionAvail(),
                ImGui::GetIO().DisplayFramebufferScale, editor.gameResolution);
            const ImVec2 size = canvas.size;
            const auto pixels = canvas.pixels;
            if (pixels.x && pixels.y) {
                const ImVec2 origin = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(origin.x + canvas.offset.x, origin.y + canvas.offset.y));
                s_GameViewportPos = ImGui::GetCursorScreenPos();
                s_GameViewportSize = size;
                s_GameViewportPixelExtent = {pixels.x, pixels.y};
                s_GameViewportVisible = true;
                editor.isGameViewportVisible = true;
                s_GameViewportDrawList = ImGui::GetWindowDrawList();
                const auto input = editor_viewport::DrawGameCanvas((ImTextureID)gameTexId, size);
                editor.isGameViewportHovered = input.hovered;
                editor.isGameViewportFocused = input.focused;
                if (!playing && !freeCameraPreview) {
                    const char* message = "Press Play to run the project in this viewport";
                    const ImVec2 textSize = ImGui::CalcTextSize(message);
                    s_GameViewportDrawList->AddText(ImVec2(s_GameViewportPos.x + (size.x - textSize.x) * 0.5f,
                        s_GameViewportPos.y + (size.y - textSize.y) * 0.5f), IM_COL32(220, 220, 220, 255), message);
                }
                else if (paused || (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouse) != 0) {
                    const char* message = paused ? "Simulation paused"
                        : "Mouse captured - Shift+F1 to release";
                    const ImVec2 labelPos(s_GameViewportPos.x + 10.0f, s_GameViewportPos.y + 10.0f);
                    const ImVec2 textSize = ImGui::CalcTextSize(message);
                    s_GameViewportDrawList->AddRectFilled(ImVec2(labelPos.x - 4, labelPos.y - 4),
                        ImVec2(labelPos.x + textSize.x + 4, labelPos.y + textSize.y + 4), IM_COL32(0, 0, 0, 180));
                    s_GameViewportDrawList->AddText(labelPos, IM_COL32(255, 255, 255, 255), message);
                }
            }
        }
        ImGui::End();
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
    }
#endif
	ImVec2 EngineUi::GetSceneViewportSize() {
		return s_SceneViewportSize;
	}
	VkExtent2D EngineUi::GetSceneViewportPixelExtent() { return s_SceneViewportPixelExtent; }
	ImVec2 EngineUi::GetSceneViewportPos() {
		return s_SceneViewportPos;
	}

	ImDrawList* EngineUi::GetSceneViewportDrawList() {
		return s_SceneViewportDrawList;
	}


#ifndef STEER_PLAYER_ONLY
	void EngineUi::DrawSceneViewport(VkDescriptorSet sceneTexId, RenderSystem* renderSys, SceneManager* sceneManager, EditorSceneAdapter& editorScene, glm::mat4& view, glm::mat4& proj, flecs::entity_t& selected_id, EditorState& editor, const RenderSettings& render) {
        // This panel stays accessible when both hierarchy and inspector are closed.
        if (editor.showEngineUi) {
            auto* play = renderSys ? renderSys->GetEditorPlayController() : nullptr;
            s_AnimationEditor.Draw(editorScene.SelectedEntity(), !play || play->IsPlaying(), play && play->IsPaused());
        }
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, editor.showEngineUi ? 1.0f : 0.0f);
		ImGui::PushStyleColor(ImGuiCol_WindowBg, editor.showEngineUi
			? editor_theme::Color(editor_theme::kViewport) : ImVec4(0.0f, 0.0f, 0.0f, 1.0f));

		const char* viewportWindowName = editor.showEngineUi ? "Scene Viewport###SceneViewportEditor": "Game View###SceneViewportFullscreen";
		ImGuiWindowFlags viewportFlags = 0;
		if (!editor.showEngineUi) {
			ImGuiViewport* mainViewport = ImGui::GetMainViewport();
			ImGui::SetNextWindowViewport(mainViewport->ID);
			ImGui::SetNextWindowPos(mainViewport->Pos, ImGuiCond_Always);
			ImGui::SetNextWindowSize(mainViewport->Size, ImGuiCond_Always);
			ImGui::SetNextWindowDockID(0, ImGuiCond_Always);
			viewportFlags = ImGuiWindowFlags_NoDecoration
				| ImGuiWindowFlags_NoDocking
				| ImGuiWindowFlags_NoMove
				| ImGuiWindowFlags_NoSavedSettings
				| ImGuiWindowFlags_NoBringToFrontOnFocus
				| ImGuiWindowFlags_NoNavFocus;
		}

        if (editor.focusSceneViewport) {
            ImGui::SetNextWindowFocus();
            editor.focusSceneViewport = false;
        }
		if (!ImGui::Begin(viewportWindowName, nullptr, viewportFlags)) {
            editor.isSceneViewportHovered = false;
            editor.isSceneViewportFocused = false;
            editor.isSceneViewportVisible = false;
            s_SceneViewportDrawList = nullptr;
            ImGui::End();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar(2);
            return;
        }
		editor.isSceneViewportVisible = true;
		editor.isSceneViewportFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
		s_SceneViewportDrawList = ImGui::GetWindowDrawList();

        bool toolbarHovered = false;
        bool frameSelection = false;
        const bool mouseCaptured = (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_NoMouse) != 0;
        if (editor.showEngineUi) {
            auto entity = editorScene.SelectedEntity();
            const bool hasEntity = editorScene.IsAlive(selected_id) && entity.has<LocalTransform>();
            const bool camera = hasEntity && entity.has<GameCameraComponent>();
            const bool light = hasEntity && entity.has<LightComponent>();
            const bool particle = renderSys && render.particlesEnabled && editor.activeParticleIndex >= 0 &&
                editor.activeParticleIndex < renderSys->GetParticles().size();
            const bool editableParticle = particle && !renderSys->IsParticleGroupSceneControlled(editor.activeParticleIndex) &&
                !renderSys->GetParticles()[editor.activeParticleIndex]->config.scenePositionControlled;
            const bool editableCamera = !camera || (entity.get<GameCameraComponent>().settings.mode == CameraMode::Free &&
                renderSys && !IsGameCameraTakenOver(renderSys->GetGameCameraState()));
            const bool canTransform = particle ? editableParticle : hasEntity && editableCamera;
            if ((particle && editor.gizmos.tool != EditorTransformTool::Select) ||
                ((camera || light) && editor.gizmos.tool == EditorTransformTool::Scale))
                editor.gizmos.tool = EditorTransformTool::Move;
            const auto toolbar = editor_gizmo::DrawToolbar(editor, particle || hasEntity,
                canTransform, particle, camera || light, renderSys ? &renderSys->GetGameCameraState() : nullptr,
                scene_numeric_baseline::Editor());
            toolbarHovered = toolbar.hovered;
            frameSelection = toolbar.focus;
            if (toolbar.alignedCamera) view = glm::inverse(editor.sceneCamera.State().camera2world);
            if (editor.isSceneViewportFocused && !mouseCaptured && !ImGui::GetIO().WantTextInput &&
                !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt && !ImGui::IsAnyItemActive() && !ImGuizmo::IsUsing() &&
                !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
                !(editor.showGameUiEditor && UIEditorWindow::WantsKeyboardCapture())) {
                if (ImGui::IsKeyPressed(ImGuiKey_Q)) editor.gizmos.tool = EditorTransformTool::Select;
                if (ImGui::IsKeyPressed(ImGuiKey_W) && canTransform) editor.gizmos.tool = EditorTransformTool::Move;
                if (ImGui::IsKeyPressed(ImGuiKey_E) && canTransform && !particle) editor.gizmos.tool = EditorTransformTool::Rotate;
                if (ImGui::IsKeyPressed(ImGuiKey_R) && canTransform && !particle && !camera && !light) editor.gizmos.tool = EditorTransformTool::Scale;
                frameSelection |= ImGui::IsKeyPressed(ImGuiKey_F);
            }
        }

		const ImVec2 viewportSize = ImGui::GetContentRegionAvail();
		const auto pixels = editor_viewport::CanvasPixelSize(viewportSize, ImGui::GetIO().DisplayFramebufferScale);
		if (!pixels.x || !pixels.y) {
			editor.isSceneViewportVisible = false;
			editor.isSceneViewportFocused = false;
			editor.isSceneViewportHovered = false;
			s_SceneViewportDrawList = nullptr;
			ImGui::End();
			ImGui::PopStyleColor();
			ImGui::PopStyleVar(2);
			return;
		}
		s_SceneViewportPos = ImGui::GetCursorScreenPos();
		s_SceneViewportSize = viewportSize;
		if (editor.showEngineUi) {
			s_SceneViewportPixelExtent = {pixels.x, pixels.y};
			proj = editor_viewport::CanvasProjection(editor.sceneCamera.State(), pixels);
		}
		editor_viewport::DrawViewportImage((ImTextureID)sceneTexId, viewportSize);
        const bool imageHovered = ImGui::IsItemHovered();
        editor.isSceneViewportHovered = imageHovered && !toolbarHovered;

		//  3. 拖放目标 (Drag & Drop)

		if (editor.showEngineUi && ImGui::BeginDragDropTarget()) {
			if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_MODEL", ImGuiDragDropFlags_AcceptBeforeDelivery)) {
				const char* droppedPath = (const char*)payload->Data;
				glm::mat4 dropTransform(1.0f);
				if (!TryBuildViewportDropTransform(ImGui::GetMousePos(), s_SceneViewportPos, s_SceneViewportSize, sceneManager, view, proj, droppedPath, dropTransform)) {
					if (renderSys) {
						renderSys->ClearModelPreview();
					}
				}
				else if (!payload->IsDelivery()) {
					if (renderSys) {
						renderSys->SetModelPreview(droppedPath, dropTransform);
					}
				}
				else if (renderSys) {
					renderSys->ClearModelPreview();
					flecs::entity spawnedEntity = SpawnDroppedModel(renderSys, sceneManager, droppedPath, dropTransform);
					if (spawnedEntity.is_valid()) {
						selected_id = spawnedEntity.id();
						LogPrint("[DragDrop] Deployed %s\n", droppedPath);
						EngineUi::ShowToast("[ Asset Deployed ]");
					}
					else {
						LogPrint("[DragDrop] Failed to deploy %s\n", droppedPath);
						EngineUi::ShowToast("[ Asset Deploy Failed ]");
					}
				}
			}
			ImGui::EndDragDropTarget();
		}
		else {
			if (!ImGui::GetDragDropPayload() && renderSys) renderSys->ClearModelPreview();
		}


		//  4. 粒子 Billboard 图标和点击// Particle billboard icons and select
		if (editor.showEngineUi && editor.gizmos.visible && editor.gizmos.particleIcons &&
            renderSys && render.particlesEnabled) {
			glm::mat4 viewProj = proj * view;
			glm::vec3 cameraPos = glm::vec3(glm::inverse(view)[3]);
			ImDrawList* drawList = ImGui::GetWindowDrawList();

			//ImGui 裁剪// ImGui clipping
			ImVec2 clipMin = s_SceneViewportPos;
			ImVec2 clipMax = ImVec2(s_SceneViewportPos.x + s_SceneViewportSize.x, s_SceneViewportPos.y + s_SceneViewportSize.y);
			drawList->PushClipRect(clipMin, clipMax, true);

			const ImVec2 iconSize(editor.gizmos.iconSize, editor.gizmos.iconSize);
			const float hitRadius = editor.gizmos.iconSize * 0.5f;

			auto& particles = renderSys->GetParticles();
			for (int i = 0; i < particles.size(); ++i) {
				glm::vec3 emitterPos = particles[i]->config.emitterPos;

				// 剔除摄像机背后的粒子// Cull particles behind the camera
				glm::vec3 pointToCam = emitterPos - cameraPos;
				if (glm::dot(pointToCam, pointToCam) < 0.01f) continue;
				glm::vec4 ndc = viewProj * glm::vec4(emitterPos, 1.0f);
				if (ndc.w <= 0.0f || ndc.z < 0.0f || ndc.z > ndc.w ||
                    std::abs(ndc.x) > ndc.w || std::abs(ndc.y) > ndc.w) continue;
				ndc /= ndc.w;

				// 算出图标在屏幕上的绝对位置// Calculate the absolute screen position of the icon
				ImVec2 screenPos;
				screenPos.x = s_SceneViewportPos.x + (ndc.x + 1.0f) * 0.5f * s_SceneViewportSize.x;
				screenPos.y = s_SceneViewportPos.y + (1.0f - ndc.y) * 0.5f * s_SceneViewportSize.y;

				//  绘制图标 // Draw the icon
				ImVec2 iconMin = ImVec2(screenPos.x - iconSize.x * 0.5f, screenPos.y - iconSize.y * 0.5f);
				ImVec2 iconMax = ImVec2(screenPos.x + iconSize.x * 0.5f, screenPos.y + iconSize.y * 0.5f);

				bool is_selected = (editor.activeParticleIndex == i);
				ImU32 iconColor = editor_theme::ColorU32(editor_theme::kPaper);

				//从粒子 config 里拿贴图 ID// Get the texture ID from the particle config
				VkDescriptorSet currentIconTex = particles[i]->config.uiIconDescriptor;


				const char* fixedTexPath = cfg::ParticleTextures[5];
				if (renderSys->particleImGuiTextureDict.count(fixedTexPath)) {
					currentIconTex = renderSys->particleImGuiTextureDict[fixedTexPath];
				}

				if (currentIconTex != VK_NULL_HANDLE) {
					drawList->AddImage((ImTextureID)currentIconTex, iconMin, iconMax, ImVec2(0, 0), ImVec2(1, -1));
				}
				else {
					// Fallback显示红圈 P// Fallback: draw a red circle with "P" if no texture is available
					drawList->AddCircleFilled(screenPos, hitRadius * 0.5f, iconColor);
					drawList->AddText(ImVec2(screenPos.x - 4, screenPos.y - 7), editor_theme::ColorU32(editor_theme::kText), "P");
				}
				drawList->AddCircle(screenPos, hitRadius, editor_theme::ColorU32(
					is_selected ? editor_theme::kAccent : editor_theme::kBorder), 0, is_selected ? 2.0f : 1.0f);


				//InvisibleButton

				// 光标移动到图标左上角
				ImGui::SetCursorScreenPos(ImVec2(screenPos.x - hitRadius, screenPos.y - hitRadius));

				ImGui::PushID(i);

				//InvisibleButton
				if (ImGui::InvisibleButton("ParticleIcon", ImVec2(hitRadius * 2, hitRadius * 2)) &&
                    !mouseCaptured && !toolbarHovered && !ImGuizmo::IsUsing()) {
					editor.activeParticleIndex = i;
                    editor.showParticlePanel = true;
					selected_id = 0; // clear
					LogPrint("[BillboardPick] Hit Particle Group %d\n", i + 1);
				}

				// 悬停状态//hover tooltip
				if (ImGui::IsItemHovered()) {
                    editor.isSceneViewportHovered = false;
					ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
					ImGui::BeginTooltip();
					ImGui::Text("[ Particle Group %d ]", i + 1);
					ImGui::Text("Click to inspect particle settings");
					ImGui::EndTooltip();
				}
				ImGui::PopID();
			}

			//结束裁剪// End clipping
			drawList->PopClipRect();
		}

        if (editor.showEngineUi && editor.gizmos.visible)
            s_AnimationEditor.Overlay(editorScene.SelectedEntity(), proj * view, s_SceneViewportPos, s_SceneViewportSize);
        if (editor.showEngineUi && DrawLightGizmos(editorScene, proj * view, editor))
            editor.isSceneViewportHovered = false;


		//  5. ImGuizmo 坐标轴
		bool drawGizmo = false;
        bool cameraGizmo = false;
        bool lightGizmo = false;
		glm::mat4 gizmoMatrix = glm::mat4(1.0f);
		if (editor.showEngineUi && renderSys && render.particlesEnabled && editor.activeParticleIndex >= 0 && editor.activeParticleIndex < renderSys->GetParticles().size()) {
			auto& particle = *renderSys->GetParticles()[editor.activeParticleIndex];
            drawGizmo = !renderSys->IsParticleGroupSceneControlled(editor.activeParticleIndex) &&
                !particle.config.scenePositionControlled;
            gizmoMatrix = glm::translate(glm::mat4(1.0f), particle.config.emitterPos);
		}
		else if (editor.showEngineUi && selected_id != 0 && editorScene.Scene()) {
			const EditorEntitySnapshot selectedEntity = editorScene.Inspect(selected_id);
			if (selectedEntity.alive && selectedEntity.hasTransform) {
				drawGizmo = true;
				gizmoMatrix = selectedEntity.worldTransform;
                auto entity = editorScene.SelectedEntity();
                cameraGizmo = entity.has<GameCameraComponent>();
                lightGizmo = entity.has<LightComponent>();
                if (cameraGizmo) {
                    const auto& camera = entity.get<GameCameraComponent>();
                    drawGizmo = camera.settings.mode == CameraMode::Free && renderSys &&
                        !IsGameCameraTakenOver(renderSys->GetGameCameraState());
                    gizmoMatrix = camera.freeTransform;
                }
                if (m_current_inspected_id != selectedEntity.id || (!ImGuizmo::IsUsing() && !ImGui::IsAnyItemActive()))
                    SyncTransformCache(selectedEntity.id, selectedEntity.transform);
			}
		}

        ImGuizmo::BeginFrame();
        EditorTransformTool tool = editor.gizmos.tool;
        if (editor.activeParticleIndex >= 0 && tool != EditorTransformTool::Select) tool = EditorTransformTool::Move;
        if ((cameraGizmo || lightGizmo) && tool == EditorTransformTool::Scale) tool = EditorTransformTool::Move;
        const bool drawHandles = drawGizmo && tool != EditorTransformTool::Select && !mouseCaptured;
        const bool handlesEnabled = drawHandles && (!toolbarHovered || ImGuizmo::IsUsing());
        ImGuizmo::Enable(handlesEnabled);
		if (drawHandles) {

			ImGuizmo::SetDrawlist(ImGui::GetWindowDrawList());
			ImGuizmo::SetOrthographic(false);
			ImGuizmo::SetRect(s_SceneViewportPos.x, s_SceneViewportPos.y, s_SceneViewportSize.x, s_SceneViewportSize.y);

            ImGuizmo::SetGizmoSizeClipSpace(editor.gizmos.handleSize);
            const auto snap = editor_gizmo::SnapValues(editor.gizmos, tool);
            s_SceneViewportDrawList->PushClipRect(s_SceneViewportPos,
                ImVec2(s_SceneViewportPos.x + s_SceneViewportSize.x, s_SceneViewportPos.y + s_SceneViewportSize.y), true);
			ImGuizmo::Manipulate(glm::value_ptr(view), glm::value_ptr(proj), editor_gizmo::Operation(tool),
                editor_gizmo::Space(editor.gizmos, tool), glm::value_ptr(gizmoMatrix), nullptr,
                editor.gizmos.snap || ImGui::GetIO().KeyCtrl ? snap.data() : nullptr);
            s_SceneViewportDrawList->PopClipRect();
            if (handlesEnabled && (ImGuizmo::IsUsing() || ImGuizmo::IsOver())) editor.isSceneViewportHovered = false;

			if (ImGuizmo::IsUsing()) {
				if (editor.activeParticleIndex >= 0) {
					renderSys->GetParticles()[editor.activeParticleIndex]->config.emitterPos = glm::vec3(gizmoMatrix[3]);
				}
				else if (selected_id != 0 && sceneManager) {
                    editorScene.SetWorldTransform(selected_id, gizmoMatrix);
                    SyncTransformCache(selected_id, editorScene.Inspect(selected_id).transform);
				}
			}
		}

        if (frameSelection && !mouseCaptured && !ImGuizmo::IsUsing()) {
            glm::mat4 target = gizmoMatrix;
            glm::vec3 minimum(-0.5f), maximum(0.5f);
            bool valid = drawGizmo || (renderSys && render.particlesEnabled && editor.activeParticleIndex >= 0 &&
                editor.activeParticleIndex < renderSys->GetParticles().size());
            if (editorScene.IsAlive(selected_id)) {
                auto entity = editorScene.SelectedEntity();
                if (entity.has<LocalTransform>()) {
                    valid = true;
                    target = glm::mat4(1);
                    editorScene.WorldBounds(selected_id, minimum, maximum);
                }
            }
            const auto& camera = editor.sceneCamera.State();
            if (valid) {
                const auto framed = editor_gizmo::FrameBounds(camera.camera2world, target, minimum, maximum,
                    camera.cameraFov, float(pixels.x) / float(pixels.y), camera.nearPlane, camera.farPlane);
                if (framed) { editor.sceneCamera.RequestFree(); editor.sceneCamera.SetFreeTransform(*framed); }
                else ShowToast("Selection exceeds the scene camera clip range");
            }
        }

		ImGui::End(); //  Viewport 闭合
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		ImGui::PopStyleVar();
	}


	void EngineUi::DrawContentBrowser(RenderSystem* renderSys, SceneManager* sceneManager, EditorState& editor) {
        if (!editor.showContentBrowser) return;
		(void)sceneManager; //The browser only needs asset browsing and drag/drop here.
		const fs::path assetsRoot("Assets");
		const std::string folderIconPath = "Assets/Textures/Folder.png"; //文件夹图标// Use Folder.png as the shared folder thumbnail source.

		// 设置初始窗口大小和位置



		if (ImGui::Begin(PanelTitle("Assets", "ContentBrowser").c_str(), &editor.showContentBrowser)) //开始绘制窗口// Begin drawing the window
		{
			if (!fs::exists(assetsRoot) || !fs::is_directory(assetsRoot)) { //Fail clearly when the Assets root is missing.
				ImGui::TextColored(editor_theme::Color(editor_theme::kError), "Folder Assets not found!");
			}
			else {
				if (!fs::is_directory(fs::u8path(s_CurrentDirectory))) { //Reset to Assets if the current folder was removed.
					s_CurrentDirectory = NormalizeAssetBrowserPath(assetsRoot);
				}

				if (ImGui::BeginTable("ContentBrowserLayout", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV)) {
					ImGui::TableSetupColumn("FolderTree", ImGuiTableColumnFlags_WidthFixed, 160.0f);
					ImGui::TableSetupColumn("AssetGrid", ImGuiTableColumnFlags_WidthStretch);

					ImGui::TableNextColumn();
					ImGui::BeginChild("ContentBrowserTree");
					ImGui::TextDisabled("Assets");
					ImGui::Separator();
					DrawAssetDirectoryTreeNode(assetsRoot, s_CurrentDirectory); //Show the full Assets folder tree instead of only Models.
					ImGui::EndChild();

					ImGui::TableNextColumn();
					ImGui::BeginChild("ContentBrowserGrid");

					const fs::path currentDirectoryPath = fs::u8path(s_CurrentDirectory);
					const std::string currentDirectoryLabel = NormalizeAssetBrowserPath(currentDirectoryPath);

#if defined(_WIN32)
                    if (ImGui::Button(_SL("Import Files..."))) ImportAssetFiles(assetsRoot, currentDirectoryPath, editor);
                    ImGui::SetItemTooltip("%s", _SL("Copy files into the current Assets folder."));
                    ImGui::SameLine();
#endif
                    if (currentDirectoryLabel != "Assets") {
                        if (ImGui::Button("Up")) s_CurrentDirectory = NormalizeAssetBrowserPath(currentDirectoryPath.parent_path());
                        ImGui::SameLine();
                    }

					//创建文件夹部分========// Create folder section ========
					if (ImGui::Button("New Folder")) //创建新文件夹// Create a new folder in the current directory.
					{
						std::snprintf(s_NewFolderName, IM_ARRAYSIZE(s_NewFolderName), "%s", "NewFolder");
						s_CreateFolderError.clear();
						ImGui::OpenPopup("CreateAssetFolderPopup"); //Create folders directly from the browser//创建文件夹直接从浏览器
					}
                    ImGui::TextWrapped("Current: %s", currentDirectoryLabel.c_str());

					if (ImGui::BeginPopupModal("CreateAssetFolderPopup", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
						ImGui::Text("Create folder in %s", currentDirectoryLabel.c_str());
						ImGui::InputText("Folder Name", s_NewFolderName, IM_ARRAYSIZE(s_NewFolderName));
						if (!s_CreateFolderError.empty()) {
							ImGui::TextColored(editor_theme::Color(editor_theme::kError), "%s", s_CreateFolderError.c_str());
						}

						if (ImGui::Button("Create")) {
							std::string createdDirectoryPath;
							if (TryCreateAssetFolder(currentDirectoryPath, s_NewFolderName, createdDirectoryPath, s_CreateFolderError)) {
								s_CurrentDirectory = createdDirectoryPath;
								EngineUi::ShowToast("[ Folder Created ]"); //Confirm creation and move into the new folder.
								ImGui::CloseCurrentPopup();
							}
						}

						ImGui::SameLine();
						if (ImGui::Button("Cancel")) {
							s_CreateFolderError.clear();
							ImGui::CloseCurrentPopup();
						}
						ImGui::EndPopup();
					}

					ImGui::Separator();
					//创建文件夹部分========//	End create folder section

					//扫描当前目录下的文件和文件夹// Enumerate folders and files in the current directory
					std::vector<fs::directory_entry> directoryEntries;
					std::vector<fs::directory_entry> fileEntries;
					std::error_code ec;
					for (const auto& entry : fs::directory_iterator(currentDirectoryPath, ec)) { // Enumerate both folders and files in the active directory.
						if (ec) {
							break;
						}
						if (entry.is_directory()) {
							directoryEntries.push_back(entry);//文件夹//fileder
						}
						else if (entry.is_regular_file()) {
							fileEntries.push_back(entry);//文件//file
						}
					}

					//按名字排序 Keep folders and files sorted by name for easier browsing.
					auto sortByName = [](const fs::directory_entry& lhs, const fs::directory_entry& rhs) {
						return ToLowerCopy(ProjectPathText(lhs.path().filename())) < ToLowerCopy(ProjectPathText(rhs.path().filename()));
						};
					std::sort(directoryEntries.begin(), directoryEntries.end(), sortByName); //Keep folders sorted before files.
					std::sort(fileEntries.begin(), fileEntries.end(), sortByName); //Keep files sorted for stable browsing.

					// 设定格子的宽度// Set the width of each cell
					const float cellSize = 118.0f; //Use a consistent tile size for all assets.
					const float panelWidth = ImGui::GetContentRegionAvail().x;
					const int columnCount = std::max(1, static_cast<int>(panelWidth / cellSize));

					if (ImGui::BeginTable("ContentGrid", columnCount)) //创建一个动态列数的表格 Create a table with a dynamic number of columns based on available width
					{
						auto drawAssetEntry = [&](const fs::path& entryPath, bool isDirectoryEntry) {
							ImGui::TableNextColumn();

							const std::string normalizedPath = NormalizeAssetBrowserPath(entryPath);
							const std::string filename = ProjectPathText(entryPath.filename());
							const std::string tileLabel = GetAssetTileLabel(entryPath);
							const ImVec2 thumbnailSize(100.0f, 100.0f);
							VkDescriptorSet previewDescriptor = VK_NULL_HANDLE;

							if (isDirectoryEntry && renderSys) {
								previewDescriptor = renderSys->GetContentBrowserThumbnail(folderIconPath); // Every folder reuses Folder.png instead of the old custom icon.
							}
							else if (!isDirectoryEntry && renderSys) {
								const ImVec2 padding = ImGui::GetStyle().FramePadding;
								const ImVec2 buttonSize(thumbnailSize.x + 2.0f * padding.x, thumbnailSize.y + 2.0f * padding.y);
								const bool clippedModel = IsModelAssetPath(entryPath) &&
									!ImGui::IsRectVisible(buttonSize);
								// Preserve the tile's footprint and ID until the model scrolls into view.
								previewDescriptor = clippedModel ? renderSys->GetImGuiTextureDescriptor(cfg::ParticleTextures[0])
									: renderSys->GetContentBrowserThumbnail(normalizedPath);
							}

							ImGui::PushID(normalizedPath.c_str());
							bool tilePressed = false; //Share click handling between folders and file tiles.
							// 画文件图标按钮// Draw the icon button
							if (previewDescriptor != VK_NULL_HANDLE) {
								const bool shouldFlipThumbnail =
									isDirectoryEntry || IsTextureAssetPath(entryPath);

								const ImVec2 uv0 = shouldFlipThumbnail
									? ImVec2(0.0f, 1.0f)
									: ImVec2(0.0f, 0.0f);

								const ImVec2 uv1 = shouldFlipThumbnail
									? ImVec2(1.0f, 0.0f)
									: ImVec2(1.0f, 1.0f);

								ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));//按钮背景透明
								ImGui::PushStyleColor(ImGuiCol_ButtonHovered, editor_theme::Color(editor_theme::kHover));
								ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));

								ImGui::ImageButton(
									filename.c_str(),
									(ImTextureID)previewDescriptor,
									thumbnailSize,
									uv0,
									uv1
								);

								ImGui::PopStyleColor(3); //Push 了 3 个颜色，所以要 Pop 3 个

								tilePressed = ImGui::IsItemClicked();
							}
							else {
								ImGui::Button(tileLabel.c_str(), thumbnailSize);
								tilePressed = ImGui::IsItemClicked();
							}

							if (isDirectoryEntry && tilePressed) {
								s_CurrentDirectory = normalizedPath;
							}

							if (!isDirectoryEntry && IsModelAssetPath(entryPath) && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) //拖拽模型文件时才设定拖拽源 Only set the drag source for model files to avoid confusion when dragging non-model assets
							{
								ImGui::SetDragDropPayload("CONTENT_BROWSER_MODEL", normalizedPath.c_str(), normalizedPath.size() + 1); //model drag-and-drop into the scene.
								ImGui::Text("Drop %s to Scene", filename.c_str());
								if (previewDescriptor) {
									ImGui::Image((ImTextureID)previewDescriptor, ImVec2(40.0f, 40.0f));
								}
								ImGui::EndDragDropSource();
							}

                            if (!isDirectoryEntry && IsSkyboxImage(entryPath) &&
                                ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                                const auto asset = ProjectPathText(entryPath.lexically_relative(assetsRoot));
                                ImGui::SetDragDropPayload("SKYBOX_ASSET", asset.c_str(), asset.size() + 1);
                                ImGui::TextUnformatted(filename.c_str());
                                ImGui::EndDragDropSource();
                            }

							if (ImGui::IsItemHovered()) //停留时显示完整路径 Hovering shows the full path as a tooltip to help distinguish similarly named assets.
							{
								ImGui::SetTooltip("%s", normalizedPath.c_str()); //Show the full path on hover for similarly named assets.
							}

							ImGui::TextWrapped("%s", filename.c_str());//显示文件名 Display the filename below the thumbnail, wrapped if it's too long.
							ImGui::PopID();
							};

						//绘制所有文件夹和文件
						for (const auto& directoryEntry : directoryEntries) {
							drawAssetEntry(directoryEntry.path(), true);
						}
						for (const auto& fileEntry : fileEntries) {
							drawAssetEntry(fileEntry.path(), false);
						}

						ImGui::EndTable();
					}

					ImGui::EndChild();
					ImGui::EndTable();
				}
			}
		}
		ImGui::End();//结束绘制窗口// End the window
	}


	void EngineUi::DrawViewportDropTarget(RenderSystem* renderSys, SceneManager* sceneManager, const glm::mat4& view, const glm::mat4& proj) {

		bool isDraggingModel = false;
		// 如果没有在拖拽，才清理模型// Only clear the model preview if we're not currently dragging a model
		if (const ImGuiPayload* p = ImGui::GetDragDropPayload()) {
			if (p->IsDataType("CONTENT_BROWSER_MODEL")) isDraggingModel = true;
		}
		else {
			if (renderSys) renderSys->ClearModelPreview();
		}

		ImGuiWindowFlags viewportFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoBackground |
			ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
			ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings |
			ImGuiWindowFlags_NoBringToFrontOnFocus;
		if (!isDraggingModel) viewportFlags |= ImGuiWindowFlags_NoInputs;

		ImGui::SetNextWindowPos(ImVec2(0, 0));
		ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));

		if (ImGui::Begin("ViewportDropTarget", nullptr, viewportFlags)) {
			ImGui::Dummy(ImGui::GetContentRegionAvail());

			if (isDraggingModel && ImGui::BeginDragDropTarget()) {
				if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_MODEL", ImGuiDragDropFlags_AcceptBeforeDelivery)) {

					const char* currentDragPath = (const char*)payload->Data;

					ImVec2 mousePos = ImGui::GetMousePos();
					ImVec2 screenSize = ImGui::GetIO().DisplaySize;
					float ndcX = (2.0f * mousePos.x) / screenSize.x - 1.0f;
					float ndcY = 1.0f - (2.0f * mousePos.y) / screenSize.y;

					glm::mat4 invProjView = glm::inverse(proj * view);
					glm::vec4 nearP = invProjView * glm::vec4(ndcX, ndcY, 0.001f, 1.0f);
					glm::vec4 farP = invProjView * glm::vec4(ndcX, ndcY, 1.0f, 1.0f);
					nearP /= nearP.w;
					farP /= farP.w;

					glm::vec3 rayOrigin = glm::vec3(nearP);
					glm::vec3 rayDir = glm::normalize(glm::vec3(farP - nearP));

					glm::vec3 targetPos = rayOrigin + rayDir * 15.0f;
					if (std::abs(rayDir.y) > 0.0001f) {
						float t = -rayOrigin.y / rayDir.y;
						if (t > 0.0f) targetPos = rayOrigin + rayDir * t;
					}

					glm::mat4 previewTransform = glm::translate(glm::mat4(1.0f), targetPos);
					if (strstr(currentDragPath, "Car")) previewTransform = glm::scale(previewTransform, glm::vec3(0.1f));
					else if (strstr(currentDragPath, "Helicopter")) previewTransform = glm::scale(previewTransform, glm::vec3(0.3f));

					if (!payload->IsDelivery()) {
						// 正在拖拽// Still dragging, show the preview
						if (renderSys) {
							renderSys->SetModelPreview(currentDragPath, previewTransform);
							// std::print("[UI] Requesting preview for {}\n", currentDragPath);
						}
					}
					else {
						//松手// Dropped, create the actual model in the scene
						if (renderSys) {
							renderSys->ClearModelPreview();
							float mass = 50.0f;
							/*if (strstr(currentDragPath, "Car")) mass = 1500.0f;
							else if (strstr(currentDragPath, "Helicopter")) mass = 3000.0f;
							else if (strstr(currentDragPath, "BaseballBat")) mass = 1.5f;*/

							//renderSys->load_additional_model(currentDragPath, false, mass, previewTransform);
							EngineUi::ShowToast("[ Real Asset Deployed ]");
						}
					}
				}
				ImGui::EndDragDropTarget();
			}
		}
		ImGui::End();
		ImGui::PopStyleVar();
	}



    bool EngineUi::SyncTransformCache(flecs::entity_t id, const glm::mat4& matrix) {
        glm::mat4 cached(1.0f);
        ImGuizmo::RecomposeMatrixFromComponents(m_ui_translation, m_ui_rotation, m_ui_scale, glm::value_ptr(cached));
        bool changed = id != m_current_inspected_id;
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row)
                changed = changed || std::abs(matrix[col][row] - cached[col][row]) > 0.0001f;
        if (changed) {
            if (!editor_transform::Decompose(matrix, m_ui_translation, m_ui_rotation, m_ui_scale)) return false;
            m_current_inspected_id = id;
        }
        return true;
    }

    void EngineUi::DrawEditorWorkspace() {
        if (editor_layout::DrawDockspace(s_ResetEditorLayout)) {
            s_ResetEditorLayout = false;
        }
    }

    void EngineUi::DrawConsole(EditorState& editor) {
        if (editor.showConsole)
            s_Console.Draw(PanelTitle("Console", "OutputConsole").c_str(), &editor.showConsole);
    }

    static float RenderSettingWidth(const char* label) {
        return std::max(80.f, ImGui::GetContentRegionAvail().x -
            ImGui::CalcTextSize(label).x - ImGui::GetStyle().ItemInnerSpacing.x);
    }

    // Numeric fields reserve part of this width for their restore button.
    static void PushRenderFieldWidth(const char* longestLabel) {
        ImGui::PushItemWidth(std::min(0.52f * ImGui::GetContentRegionAvail().x, RenderSettingWidth(longestLabel)));
    }

    static void DrawRadianceCascadeSettings(RadianceCascadeSettings& rc) {
        using RC = RadianceCascadeSettings;
        PushRenderFieldWidth(_SL("RC base directions"));
        numeric_edit::SliderInt(_SL("RC cascades"), &rc.cascadeCount, RC::kMinCascadeCount, RC::kMaxCascadeCount,
            "%d", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Splits the GI radius into distance intervals. Each farther cascade uses fewer probes and more directions."));
        const char* spacings[] = {"4 px", "8 px"};
        int spacing = rc.probeSpacing == RC::kProbeSpacings[1] ? 1 : 0;
        if (ImGui::Combo(_SL("RC probe spacing"), &spacing, spacings, IM_ARRAYSIZE(spacings)))
            rc.probeSpacing = RC::kProbeSpacings[spacing];
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Distance between the nearest cascade's probes in render pixels. Smaller spacing preserves local detail at higher GPU cost."));
        const char* directions[] = {"8", "16"};
        int base = rc.baseDirections == RC::kBaseDirections[1] ? 1 : 0;
        if (ImGui::Combo(_SL("RC base directions"), &base, directions, IM_ARRAYSIZE(directions)))
            rc.baseDirections = RC::kBaseDirections[base];
        numeric_edit::SliderInt(_SL("RC trace steps"), &rc.steps, RC::kMinSteps, RC::kMaxSteps,
            "%d", ImGuiSliderFlags_AlwaysClamp);
        numeric_edit::SliderFloat(_SL("RC interval scale"), &rc.intervalScale, RC::kMinIntervalScale, RC::kMaxIntervalScale,
            "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Higher values concentrate the inner cascades closer to the receiver while keeping the same GI radius."));
        numeric_edit::SliderFloat(_SL("RC thickness"), &rc.thickness, RC::kMinThickness, RC::kMaxThickness,
            "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Estimated surface thickness in scene units. Larger values can catch missed hits but may occlude gaps."));
        numeric_edit::SliderFloat(_SL("RC history weight"), &rc.temporalWeight, 0.0f, RC::kMaxTemporalWeight,
            "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Higher weights reduce flicker but respond more slowly to lighting changes. Set to zero to inspect a single frame."));
        const char* views[] = {_SL("Normal shading"), _SL("Probe grid"), _SL("Cascade radiance"),
            _SL("Transmittance"), _SL("Confidence")};
        ImGui::Combo(_SL("RC debug view"), &rc.debugView, views, IM_ARRAYSIZE(views));
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("RC diagnostics override SSGI and sky debug views and are not saved with the scene."));
        const int maxCascade = std::max(0, rc.cascadeCount - 1);
        rc.debugCascade = std::clamp(rc.debugCascade, 0, maxCascade);
        if (rc.debugView >= 1 && rc.debugView <= 3 && maxCascade > 0) {
            const auto* saved = scene_numeric_baseline::Render();
            const int savedCascade = saved ? std::clamp(saved->ssgi.rc.debugCascade, 0, maxCascade) : 0;
            const numeric_edit::BaselineScope baseline(rc.debugCascade, saved ? &savedCascade : nullptr);
            numeric_edit::SliderInt(_SL("RC debug cascade"), &rc.debugCascade, 0, maxCascade, "C%d", ImGuiSliderFlags_AlwaysClamp);
        }
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset Radiance Cascades"))) rc = RC{};
    }

    static void DrawAtmosphereSettings(AtmosphereSettings& sky, const SkyboxStatus& status) {
        namespace limits = atmosphere_limits;
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.46f);
        ImGui::Checkbox(_SL("Use solar clock"), &sky.useTimeOfDay);
        ImGui::SetItemTooltip("%s", _SL("Use local solar time, date and latitude to drive the sun. Turn off to follow an existing primary directional light."));
        if (status.dynamicSky) {
            if (sky.useTimeOfDay) {
                const int minutes = static_cast<int>(std::round(status.solarTime * 60.f)) % 1440;
                ImGui::Text(_SL("Solar %02d:%02d"), minutes / 60, minutes % 60);
                ImGui::SameLine();
            }
            ImGui::Text(_SL("Elevation %.1f deg"), status.sunElevation);
        }
        if (sky.useTimeOfDay) {
            if (ImGui::Checkbox(_SL("Day / night cycle"), &sky.animateTime) && !sky.animateTime && status.dynamicSky)
                sky.timeHours = std::clamp(status.solarTime, 0.f, limits::kMaxHours);
            ImGui::SetItemTooltip("%s", _SL("Scenes save the start time. Turn the cycle off to keep the current time."));
            if (sky.animateTime) {
                ImGui::Checkbox(_SL("Adjust cycle speed"), &sky.overrideCycleSpeed);
                ImGui::SetItemTooltip("%s", _SL("Turn off to restore the original day length without changing the current time."));
                if (sky.overrideCycleSpeed) {
                    // Shorter days run faster, so the fastest setting is on the right.
                    ImGui::SliderFloat(_SL("Cycle speed"), &sky.overrideDayLengthSeconds, limits::kMaxDayLength,
                        limits::kMinDayLength, _SL("%.1f s/day"), clamp | ImGuiSliderFlags_Logarithmic);
                    ImGui::SetItemTooltip("%s", _SL("Drag right to speed up. At maximum speed, 24 hours pass in 7 seconds."));
                } else {
                    ImGui::SliderFloat(_SL("Day length"), &sky.dayLengthSeconds, limits::kMinDayLength,
                        limits::kMaxDayLength, "%.0f s", clamp | ImGuiSliderFlags_Logarithmic);
                }
            }
            ImGui::SliderFloat(sky.animateTime ? _SL("Start time") : _SL("Solar time"), &sky.timeHours,
                0.f, limits::kMaxHours, "%.2f h", clamp);
            constexpr const char* presets[] = {"00:00", "06:00", "12:00", "18:00"};
            for (int i = 0; i < IM_ARRAYSIZE(presets); ++i) {
                if (i) ImGui::SameLine();
                if (ImGui::SmallButton(presets[i])) {
                    sky.timeHours = 6.f * i;
                    sky.animateTime = false;
                }
            }
            if (ImGui::TreeNode(_SL("Sun path"))) {
                ImGui::SliderFloat(_SL("Latitude"), &sky.latitude, -limits::kMaxLatitude, limits::kMaxLatitude, "%.1f deg", clamp);
                ImGui::SliderInt(_SL("Day of year"), &sky.dayOfYear, 1, limits::kMaxDayOfYear, "%d", clamp);
                ImGui::SetItemTooltip("%s", _SL("Day 1 is January 1. Day 172 is near the June solstice."));
                ImGui::SliderFloat(_SL("North rotation"), &sky.northDegrees, -limits::kMaxAngle, limits::kMaxAngle, "%.1f deg", clamp);
                ImGui::SetItemTooltip("%s", _SL("At 0 degrees north is +Z. At 90 degrees north is +X."));
                ImGui::TreePop();
            }
        }
        ImGui::SliderFloat(_SL("Sun intensity"), &sky.sunIntensity, 0.f, limits::kMaxSunIntensity, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("The atmosphere sets the primary light's color and intensity without editing the light entity."));
        if (ImGui::TreeNode(_SL("Atmospheric scattering"))) {
            ImGui::SliderFloat(_SL("Rayleigh"), &sky.rayleigh, limits::kMinRayleigh, limits::kMaxRayleigh, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Molecules scatter blue light more strongly, warming the sun near the horizon."));
            ImGui::SliderFloat(_SL("Mie"), &sky.mie, 0.f, limits::kMaxMie, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Aerosols add haze and a glow around the sun."));
            ImGui::SliderFloat(_SL("Ozone"), &sky.ozone, 0.f, limits::kMaxOzone, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Ozone absorption affects sky colors most at low sun angles."));
            ImGui::TreePop();
        }
        ImGui::Checkbox(_SL("Clouds"), &sky.clouds);
        if (sky.clouds && ImGui::TreeNodeEx(_SL("Clouds and shadows"), ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::SliderFloat(_SL("Cloud cover"), &sky.cloudCoverage, 0.f, 1.f, "%.2f", clamp);
            ImGui::SliderFloat(_SL("Cloud density"), &sky.cloudDensity, 0.f, limits::kMaxCloudDensity, "%.2f", clamp);
            ImGui::SliderFloat(_SL("Cloud height"), &sky.cloudHeight, limits::kMinCloudHeight, limits::kMaxCloudHeight, "%.0f m", clamp);
            ImGui::SliderFloat(_SL("Wind speed"), &sky.windSpeed, 0.f, limits::kMaxWindSpeed, "%.1f m/s", clamp);
            ImGui::SetItemTooltip("%s", _SL("Set wind speed to zero to stop cloud motion."));
            ImGui::SliderFloat(_SL("Wind direction"), &sky.windDegrees, -limits::kMaxAngle, limits::kMaxAngle, "%.1f deg", clamp);
            ImGui::SetItemTooltip("%s", _SL("Clouds move toward +X at 0 degrees and +Z at 90 degrees."));
            ImGui::SliderFloat(_SL("Cloud shadows"), &sky.cloudShadow, 0.f, 1.f, "%.2f", clamp);
            ImGui::TreePop();
        }
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset atmosphere"))) {
            sky = AtmosphereSettings{};
            sky.enabled = true;
        }
        if (status.updatingIbl) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", _SL("Updating IBL..."));
        }
    }

    static void DrawSkyboxSettings(EnvironmentLightingSettings& env, EditorState& editor, const SkyboxStatus& status) {
        ImGui::PushID("EnvironmentSkybox");
        ImGui::TextUnformatted(_SL("Skybox source"));
        const char* automatic = _SL("Automatic (scene default)");
        const char* physical = _SL("Physical atmosphere");
        const char* imageLabel = env.skyboxAsset.empty() ? automatic : env.skyboxAsset.c_str();
        const auto selectImage = [&](const std::string& image) {
            env.skyboxAsset = image;
            env.atmosphere.enabled = false;
        };
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##SkyboxAsset", env.atmosphere.enabled ? physical : imageLabel,
            ImGuiComboFlags_HeightLarge)) {
            // The project mount can change between invocations. Enumerate only
            // on open, so large asset trees do not incur per-frame file IO.
            static std::vector<std::string> images;
            static ImGuiTextFilter filter;
            static std::error_code error;
            if (ImGui::IsWindowAppearing()) {
                images.clear();
                filter.Clear();
                const fs::path root("Assets");
                const auto options = fs::directory_options::skip_permission_denied;
                for (fs::recursive_directory_iterator it(root, options, error), end; !error && it != end; it.increment(error)) {
                    std::error_code ignored;
                    if (IsSkyboxImage(it->path()) && it->is_regular_file(ignored) && !it->is_symlink(ignored) &&
                        IsSkyboxLayout(it->path()))
                        images.push_back(ProjectPathText(it->path().lexically_relative(root)));
                }
                std::sort(images.begin(), images.end(), [](const auto& a, const auto& b) {
                    const bool first = a.starts_with("Skybox/"), second = b.starts_with("Skybox/");
                    return first != second ? first : a < b;
                });
            }
            if (ImGui::Selectable(physical, env.atmosphere.enabled)) env.atmosphere.enabled = true;
            if (ImGui::Selectable(automatic, !env.atmosphere.enabled && env.skyboxAsset.empty())) selectImage({});
            ImGui::Separator();
            filter.Draw(_SL("Filter"), ImGui::GetContentRegionAvail().x * 0.7f);
            if (error) ImGui::TextWrapped("%s", _SL("Could not list all images under Assets."));
            if (images.empty()) ImGui::TextWrapped("%s", _SL("Import a 2:1 panorama or 4x3 cross in Assets."));
            for (const auto& image : images) {
                if (!filter.PassFilter(image.c_str())) continue;
                if (ImGui::Selectable(image.c_str(), !env.atmosphere.enabled && image == env.skyboxAsset)) selectImage(image);
                ImGui::SetItemTooltip("%s", image.c_str());
            }
            ImGui::EndCombo();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const auto* payload = ImGui::AcceptDragDropPayload("SKYBOX_ASSET"))
                selectImage(static_cast<const char*>(payload->Data));
            ImGui::EndDragDropTarget();
        }
        ImGui::SetItemTooltip("%s", _SL("Choose a physical atmosphere or drop a 2:1 panorama or 4x3 cross. Use Assets > Import Files for HDR, PNG and JPEG images."));
        if (!status.dynamicSky && !status.activeAsset.empty()) ImGui::TextWrapped(_SL("Active sky  %s"), status.activeAsset.c_str());
        if (status.loading && !env.atmosphere.enabled) ImGui::TextWrapped(_SL("Loading  %s"), env.skyboxAsset.empty() ? automatic : env.skyboxAsset.c_str());
        if (!status.error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, editor_theme::Color(editor_theme::kError));
            ImGui::TextWrapped(_SL("Skybox load failed. %s"), status.error.c_str());
            ImGui::PopStyleColor();
        }
        if (env.atmosphere.enabled) {
            DrawAtmosphereSettings(env.atmosphere, status);
        } else {
            ImGui::BeginDisabled(status.loading);
            if (ImGui::Button(_SL("Reload skybox"))) ++editor.skyboxReloadSequence;
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(env.skyboxAsset.empty());
            if (ImGui::Button(_SL("Use scene default"))) env.skyboxAsset.clear();
            ImGui::EndDisabled();
        }
        if (editor.editorViewportBackdrop && editor.renderMode == 0)
            ImGui::Checkbox(_SL("Show Viewport Skybox"), &editor.editorViewportSkybox);
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        numeric_edit::SliderFloat(_SL("Background EV"), &env.backgroundEv, EnvironmentLightingSettings::kMinBackgroundEv,
            EnvironmentLightingSettings::kMaxBackgroundEv, "%+.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("Changes only the visible sky. IBL, reflections and probe lighting keep their original brightness."));
        ImGui::PopID();
    }

    template<class Gi>
    static void DrawGiSkySettings(Gi& gi, const RenderSettings& render, const RenderOverrides& overrides) {
        using SkyMode = decltype(gi.skyMode);
        constexpr bool screenSpace = std::is_same_v<Gi, ScreenSpaceGiSettings>;
        // The fallback keeps its own sky settings.
        ImGui::PushID(screenSpace ? "ssgiSky" : "ddgiSky");
        PushRenderFieldWidth(_SL("Sky Radiance Clamp"));
        const char* modes[] = {_SL("Legacy IBL"), screenSpace ? _SL("SSGI") : _SL("DDGI")};
        int mode = static_cast<int>(gi.skyMode);
        if (ImGui::Combo(_SL("Sky Lighting Mode"), &mode, modes, IM_ARRAYSIZE(modes))) {
            gi.skyMode = static_cast<SkyMode>(mode);
            gi.skyOnly = gi.skyOcclusion = false;
        }
        if (gi.skyMode != SkyMode::LegacyIbl) {
            ImGui::TextWrapped("%s", screenSpace
                ? _SL("SSGI uses visible surfaces to estimate diffuse sky occlusion. Specular IBL stays active when enabled.")
                : _SL("Probes handle diffuse sky lighting. Specular IBL stays active when enabled."));
            if (!overrides.IblEnabled(render))
                ImGui::TextWrapped("%s", _SL("IBL is off. Check Environment / IBL and the scene override."));
            else if (render.environment.intensity <= 0.f || render.environment.diffuseIntensity <= 0.f)
                ImGui::TextWrapped("%s", _SL("Raise Total intensity and Diffuse strength above zero in Environment / IBL."));
            constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
            numeric_edit::SliderFloat(_SL("Sky Intensity"), &gi.skyIntensity, 0.0f, Gi::kMaxIntensity, "%.2f", clamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Multiplies total and diffuse IBL strength independently of bounce strength."));
            numeric_edit::SliderFloat(_SL("Sky Contribution"), &gi.skyContribution, 0.0f, 1.0f, "%.2f", clamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(_SL("Blend diffuse sky lighting from legacy IBL at 0 to %s at 1."), modes[1]);
            if constexpr (!screenSpace) {
                numeric_edit::SliderFloat(_SL("Sky Radiance Clamp"), &gi.skyRadianceClamp, Gi::kMinRadianceClamp,
                    Gi::kMaxRadianceClamp, "%.2f", clamp);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s", _SL("Limits bright sky samples seen by probe rays."));
            }
            if constexpr (screenSpace) {
                if (!gi.SkyActive()) gi.skyOnly = gi.skyOcclusion = false;
                ImGui::BeginDisabled(!gi.SkyActive() || gi.CascadeDebugActive());
            }
            if (ImGui::Checkbox(_SL("Show Sky GI Only"), &gi.skyOnly) && gi.skyOnly)
                gi.indirectOnly = gi.skyOcclusion = false;
            if (ImGui::Checkbox(_SL("Sky Occlusion Debug"), &gi.skyOcclusion) && gi.skyOcclusion)
                gi.indirectOnly = gi.skyOnly = false;
            if (gi.DebugView() == 3u)
                ImGui::TextWrapped("%s", _SL("White shows visible sky. Black shows full occlusion."));
            if constexpr (screenSpace) ImGui::EndDisabled();
        }
        ImGui::PopItemWidth();
        ImGui::PopID();
    }


    static void DrawDdgiEmitterPolicy(DdgiSettings& ddgi) {
        const char* policies[]{_SL("Auto"), _SL("On"), _SL("Off")};
        int policy = static_cast<int>(ddgi.emitterPolicy);
        ImGui::TextUnformatted(_SL("Explicit static emitter sampling"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##StaticEmitterPolicy", &policy, policies, IM_ARRAYSIZE(policies)))
            ddgi.emitterPolicy = static_cast<DdgiEmitterPolicy>(policy);
        ImGui::SetItemTooltip("%s\n%s\n%s", _SL("Auto enables explicit sampling on adapted large grids or with ReSTIR DI."),
            _SL("On samples eligible static emitters explicitly at any scene size."),
            _SL("Off keeps emission on probe hits only."));
    }

    static void DrawEmitterSampling(RenderSettings& render) {
        using D = DdgiSettings;
        auto& ddgi = render.ddgi;
        const char* methods[]{_SL("Legacy"), _SL("ReSTIR DI (v1)"), _SL("ReSTIR DI 2"), _SL("Unified ReSTIR DI"),
            _SL("Adaptive unified DI (12.3)"), _SL("Enhanced emitters (12.4)"), _SL("Stable highlights (12.5)")};
        int method = !ddgi.restirDi ? 0 : ddgi.restirV2 ? 2 : 1;
        if (render.independentEmitters && render.unifiedDi)
            method = !render.adaptiveUnifiedDi ? 3 : !render.enhancedEmitterDi ? 4 : render.stableEmitterDi ? 6 : 5;
        // Keep the version visible even in a narrow dock.
        ImGui::TextUnformatted(_SL("Emitter sampling method"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##StaticEmitterSampling", &method, methods, render.independentEmitters ? IM_ARRAYSIZE(methods) : 3)) {
            if (render.independentEmitters) {
                render.unifiedDi = method >= 3;
                render.adaptiveUnifiedDi = method >= 4;
                render.enhancedEmitterDi = method >= 5;
                render.stableEmitterDi = method == 6;
                if (!render.stableEmitterDi) render.localVisibilityOnly = false;
            }
            ddgi.restirDi = method != 0;
            ddgi.restirV2 = method >= 2;
        }
        ImGui::SetItemTooltip("%s", render.independentEmitters
            ? _SL("Unified ReSTIR DI samples point lights, spotlights and static emitters together.")
            : _SL("Selects static emitters for direct lighting on visible surfaces."));
        if (method >= 3) {
            ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Local light share")));
            numeric_edit::SliderFloat(_SL("Local light share"), &render.localLightShare, 0.1f, 0.9f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("%s", _SL("Fraction of candidates drawn from point lights and spotlights. The rest come from static emitters."));
        }
        if (method == 0) return;
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        if (method >= 4) {
            ImGui::SetNextItemWidth(RenderSettingWidth(_SL("DI importance")));
            numeric_edit::SliderFloat(_SL("DI importance"), &render.diImportance, 0.f, 1.f, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Fraction of local light samples drawn by importance."));
            ImGui::SetNextItemWidth(RenderSettingWidth(_SL("DI stability")));
            numeric_edit::SliderFloat(_SL("DI stability"), &render.diStability, 0.f, 1.f, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Strength of history stabilization for direct lighting."));
            ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Visibility budget")));
            numeric_edit::SliderInt(_SL("Visibility budget"), &render.diVisibilityBudget, 1, 4, "%d", clamp);
            ImGui::SetItemTooltip("%s", _SL("Maximum fresh sample visibility tests per receiver per frame, excluding the final reuse test."));
        }
        if (method >= 5) {
            auto slider = [&](const char* label, float& value, float low, float high, const char* tip) {
                ImGui::SetNextItemWidth(RenderSettingWidth(label));
                numeric_edit::SliderFloat(label, &value, low, high, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", tip);
            };
            slider(_SL("Emitter range"), render.emitterRange, 0.5f, 2.f,
                _SL("Scales the influence radius of static emitters only."));
            slider(_SL("Emitter direction"), render.emitterDirection, 0.f, 1.f,
                _SL("Weights static emission by the geometric normal direction."));
            slider(_SL("Emitter specular"), render.emitterSpecular, 0.f, 2.f,
                _SL("Scales GGX highlights from static emitters. Zero disables them."));
            slider(_SL("Emitter roughness"), render.emitterRoughness, 0.06f, 0.6f,
                _SL("Minimum roughness for static emitter highlights."));
            slider(_SL("Area calibration"), render.emitterCalibration, 0.f, 1.f,
                _SL("Static emitter energy: 0 uses twice the geometric area as before, 1 uses the actual area."));
            if (method == 6) {
                slider(_SL("Specular importance"), render.emitterSpecularImportance, 0.f, 1.f,
                    _SL("Favor static emitters that are likely to produce a specular highlight."));
                ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Specular history")));
                numeric_edit::SliderInt(_SL("Specular history"), &render.emitterSpecularHistory, 1, 64, "%d", clamp);
                ImGui::SetItemTooltip("%s", _SL("Maximum history in frames for static emitter highlights."));
                slider(_SL("Highlight response"), render.emitterSpecularResponse, 0.f, 1.f,
                    _SL("Higher values discard history faster during motion or brightness changes."));
                if (ImGui::Checkbox(_SL("Local RT visibility (12.6)"), &render.localSpecularVisibility) && !render.localSpecularVisibility)
                    render.localVisibilityOnly = false;
                ImGui::SetItemTooltip("%s", _SL("For shadow-casting point lights and spotlights, specular and diffuse lighting share the same ray-traced visibility."));
                if (render.localSpecularVisibility) {
                    const char* shadowModes[]{_SL("Per-pixel hard shadows (12.6)"), _SL("Adaptive hard shadows (12.7)"),
                        _SL("Soft shadows (12.8)"), _SL("Adaptive penumbra (12.9)")};
                    ImGui::TextUnformatted(_SL("Local shadow mode"));
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    ImGui::Combo("##LocalShadowMode", &render.localVisibilityMode, shadowModes, IM_ARRAYSIZE(shadowModes));
                    if (render.localVisibilityMode >= 1)
                        slider(_SL("Visibility reuse"), render.localVisibilityReuse, 0.f, 1.f,
                            _SL("Higher values allow wider reuse of visibility results. Zero tests every pixel."));
                    if (render.localVisibilityMode >= 2)
                        slider(_SL("Local light radius (m)"), render.localLightRadius, 0.f, 1.f,
                            _SL("All local lights share this radius. Larger lights widen the penumbra. Zero restores adaptive hard shadows."));
                    if (render.localVisibilityMode == 3) {
                        slider(_SL("Angle cutoff (deg)"), render.localPenumbraAngle, 0.f, 3.f,
                            _SL("Lights below this angular radius use fewer initial samples. Raise it to save work. Zero keeps all initial samples."));
                        ImGui::Checkbox(_SL("Refine penumbra"), &render.localPenumbraRefine);
                        ImGui::SetItemTooltip("%s", _SL("Use up to 8 samples for partial shadows. Turning this off limits sampling to 4."));
                    }
                    slider(_SL("Local RT distance"), render.localVisibilityDistance, 1.f, 150.f,
                        _SL("Maximum distance from the camera to the receiving surface."));
                    ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Local RT budget")));
                    numeric_edit::SliderInt(_SL("Local RT budget"), &render.localVisibilityBudget, 1, 4, "%d", clamp);
                    ImGui::SetItemTooltip("%s", _SL("Maximum number of shadow-casting local lights. Selected lights beyond this budget keep the previous visibility method."));
                    if (ImGui::Checkbox(_SL("Local occlusion only"), &render.localVisibilityOnly) && render.localVisibilityOnly)
                        render.emitterOnly = false;
                    if (render.localVisibilityOnly)
                        ImGui::TextWrapped("%s", _SL("Red means occluded, green means visible. Mixed colors indicate a penumbra or multiple lights."));
                }
            }
        }
        ImGui::PushItemWidth(std::min({0.52f * ImGui::GetContentRegionAvail().x, RenderSettingWidth(_SL("ReSTIR candidates")),
            RenderSettingWidth(_SL("ReSTIR history")), RenderSettingWidth(_SL("Energy correction"))}));
        numeric_edit::SliderInt(_SL("ReSTIR candidates"), &ddgi.restirCandidates, D::kMinRestirCandidates, D::kMaxRestirCandidates, "%d", clamp);
        ImGui::SetItemTooltip("%s", _SL("Maximum candidates per receiver, even with adaptive sampling."));
        if (method >= 2) {
            ImGui::Checkbox(_SL("Adaptive candidates"), &ddgi.restirAdaptive);
            ImGui::SetItemTooltip("%s", _SL("Adjust the candidate count per receiver. Turn off to use the full budget."));
            ImGui::BeginDisabled(!ddgi.restirAdaptive);
            numeric_edit::SliderInt(_SL("Min candidates"), &ddgi.restirMinCandidates,
                D::kMinRestirCandidates, D::kMaxRestirCandidates, "%d", clamp);
            ImGui::SetItemTooltip("%s", _SL("The effective minimum is the lower of this value and ReSTIR candidates."));
            ImGui::EndDisabled();
            numeric_edit::SliderFloat(_SL("Energy correction"), &ddgi.restirCorrection, 0.f, 1.f, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Reduce brightness bias from sample reuse. Zero disables correction."));
            numeric_edit::SliderFloat(_SL("Motion recovery"), &ddgi.restirRecovery, 0.f, 1.f, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Increase to clear lighting trails faster after motion."));
        }
        numeric_edit::SliderInt(_SL("ReSTIR history"), &ddgi.restirHistory, 0, 32, "%d", clamp);
        ImGui::SetItemTooltip("%s", _SL("History in frames. Zero disables temporal reuse."));
        numeric_edit::SliderInt(_SL("ReSTIR neighbors"), &ddgi.restirNeighbors, 0, 4, "%d", clamp);
        ImGui::SetItemTooltip("%s", _SL("Zero disables spatial reuse."));
        ImGui::BeginDisabled(ddgi.restirNeighbors == 0);
        numeric_edit::SliderFloat(_SL("ReSTIR radius"), &ddgi.restirRadius, 1.f, 8.f, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Search radius in downsampled grid steps."));
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
    }

    static void DrawDdgiCharacterSwitches(DdgiSettings& ddgi) {
        ImGui::Checkbox(_SL("Skinned indirect occlusion"), &ddgi.skinnedOcclusion);
        ImGui::SetItemTooltip("%s", _SL("Animated meshes can block light reaching a probe hit. Probe placement stays rigid."));
        if (ddgi.skinnedOcclusion) {
            ImGui::Checkbox(_SL("Character bounce and sky"), &ddgi.skinnedBounce);
            ImGui::SetItemTooltip("%s", _SL("Probe rays also hit character materials and block sky rays. Legacy IBL keeps its sky."));
        }
    }

    static void DrawDdgiSettings(RenderSettings& render, const RenderOverrides& overrides, EditorState& editor,
        const RenderCapabilities& capabilities) {
        using D = DdgiSettings;
        auto& ddgi = render.ddgi;
        const auto& status = capabilities.ddgi;
        PushRenderFieldWidth(_SL("Local budget share"));
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        ImGui::Checkbox(_SL("Fit grid to scene"), &ddgi.autoBounds);
        ImGui::SetItemTooltip("%s", _SL("Probe spacing and volume size are computed from scene bounds in auto-fit mode."));
        numeric_edit::DragInt3(_SL("Probes (XYZ)"), ddgi.counts.data(), 0.1f, D::kMinCount, D::kMaxCount, "%d", clamp);
        if (ddgi.autoBounds) {
            if (status.active && ImGui::TreeNode(_SL("Grid dimensions"))) {
                ImGui::TextWrapped(_SL("Probe Spacing (XYZ)  %.2f / %.2f / %.2f"),
                    status.spacing[0], status.spacing[1], status.spacing[2]);
                // Auto-fit leaves a 0.8-cell margin at either end of each axis.
                ImGui::TextWrapped(_SL("Volume Size (XYZ)  %.2f / %.2f / %.2f"),
                    status.spacing[0] * (ddgi.counts[0] + 0.6f), status.spacing[1] * (ddgi.counts[1] + 0.6f),
                    status.spacing[2] * (ddgi.counts[2] + 0.6f));
                ImGui::TreePop();
            }
        } else {
            // Manual grids leave half a cell outside the first and last probe.
            std::array<float, 3> spacing{};
            for (std::size_t axis = 0; axis < spacing.size(); ++axis)
                spacing[axis] = ddgi.size[axis] / ddgi.counts[axis];
            {
                const auto* saved = scene_numeric_baseline::Render();
                std::array<float, 3> savedSpacing{};
                if (saved)
                    for (std::size_t axis = 0; axis < spacing.size(); ++axis)
                        savedSpacing[axis] = saved->ddgi.size[axis] / saved->ddgi.counts[axis];
                const numeric_edit::BaselineScope baseline(spacing, saved ? &savedSpacing : nullptr);
                if (numeric_edit::DragFloat3(_SL("Probe Spacing"), spacing.data(), 0.1f, D::kMinSize / D::kMaxCount,
                        D::kMaxSize / D::kMinCount, "%.2f", clamp))
                    for (std::size_t axis = 0; axis < spacing.size(); ++axis)
                        if (std::isfinite(spacing[axis]))
                            ddgi.size[axis] = std::clamp(spacing[axis] * ddgi.counts[axis], D::kMinSize, D::kMaxSize);
            }
            ImGui::SetItemTooltip("%s", _SL("Editing spacing adjusts the manual volume size and keeps the probe counts."));
            numeric_edit::DragFloat3(_SL("Volume Size"), ddgi.size.data(), 0.1f, D::kMinSize, D::kMaxSize, "%.2f", clamp);
            numeric_edit::DragFloat3(_SL("Grid center"), ddgi.center.data(), 0.1f, 0.0f, 0.0f, "%.2f");
        }
        ImGui::Separator();
        numeric_edit::SliderInt(_SL("Rays per probe"), &ddgi.raysPerProbe, D::kMinRays, D::kMaxRays, "%d", clamp);
        numeric_edit::SliderInt(_SL("Update Budget"), &ddgi.probesPerFrame, D::kMinBudget, D::kMaxBudget, "%d", clamp);
        const bool automaticNear = ddgi.autoBounds && ddgi.adaptLargeScenes && status.largeScene;
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(_SL("Maximum probe updates per frame."));
            const bool useNear = automaticNear || ddgi.nearField;
            const int count = ddgi.counts[0] * ddgi.counts[1] * ddgi.counts[2];
            const int budget = std::clamp(ddgi.probesPerFrame, 1, useNear ? 2 * count : count);
            if (useNear)
                ImGui::Text(_SL("Both grids share up to %d updates and %d probe rays per frame."),
                    budget, budget * ddgi.raysPerProbe);
            else if (ddgi.schedule == DdgiSchedule::LocalPriority)
                ImGui::Text(_SL("Up to %d probe rays per frame. Local work shares this budget."), budget * ddgi.raysPerProbe);
            else
                ImGui::Text(_SL("Full grid in %d frames at up to %d probe rays per frame."),
                    (count + budget - 1) / budget, budget * ddgi.raysPerProbe);
            ImGui::EndTooltip();
        }
        const char* schedules[]{_SL("Round robin"), _SL("Local priority")};
        int schedule = static_cast<int>(ddgi.schedule);
        if (ImGui::Combo(_SL("Probe scheduling"), &schedule, schedules, IM_ARRAYSIZE(schedules))) {
            ddgi.schedule = static_cast<DdgiSchedule>(schedule);
            ddgi.showLocalUpdates = false;
        }
        ImGui::SetItemTooltip("%s", _SL("Select Local priority to update probes near a moving pose first."));
        if (ddgi.schedule == DdgiSchedule::LocalPriority) {
            numeric_edit::SliderFloat(_SL("Local budget share"), &ddgi.localBudget, D::kMinLocalBudget, D::kMaxLocalBudget, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Fraction of each grid's budget for moving rigid objects and characters. Unused updates return to the normal sweep."));
            numeric_edit::SliderFloat(_SL("Local radius"), &ddgi.localRadius, D::kMinLocalRadius, D::kMaxLocalRadius, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Expand the previous and current bounds by this many probe cells. Placement checks keep their own safe range."));
            if (ImGui::Checkbox(_SL("Show local updates"), &ddgi.showLocalUpdates) && ddgi.showLocalUpdates)
                ddgi.showProbes = false;
            if (ddgi.showLocalUpdates)
                ImGui::TextWrapped("%s", _SL("Magenta = prioritized, green = reached by the regular sweep. White rings mark near-grid probes."));
            if (ImGui::Button(_SL("Reset local scheduling"))) {
                ddgi.localBudget = D{}.localBudget;
                ddgi.localRadius = D{}.localRadius;
                ddgi.showLocalUpdates = false;
            }
        }
        DrawDdgiCharacterSwitches(ddgi);
        if (ddgi.skinnedOcclusion) {
            const bool priority = ddgi.schedule == DdgiSchedule::LocalPriority;
            if (priority || ddgi.fastResponse) {
                numeric_edit::SliderFloat(_SL("Pose radius"), &ddgi.skinnedRadius,
                    D::kMinSkinRadius, D::kMaxSkinRadius, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Extra cells around the old and new pose. Shares the local update budget."));
                ImGui::BeginDisabled(!ddgi.fastResponse);
                numeric_edit::SliderFloat(_SL("Pose response"), &ddgi.skinnedResponse, 0.f, 1.f, "%.2f", clamp);
                ImGui::EndDisabled();
                if (!ddgi.fastResponse) ImGui::TextWrapped("%s", _SL("Enable fast response to adjust pose response."));
                else ImGui::SetItemTooltip("%s", _SL("Reject old lighting faster when a moving character changes visibility."));
                if (ImGui::Button(_SL("Reset pose tuning"))) {
                    ddgi.skinnedRadius = D{}.skinnedRadius;
                    ddgi.skinnedResponse = D{}.skinnedResponse;
                }
            }
        }
        ImGui::Separator();
        numeric_edit::SliderFloat(_SL("History Weight"), &ddgi.hysteresis, 0.0f, D::kMaxHysteresis, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Higher weights smooth noise and delay the response to lighting changes."));
        numeric_edit::SliderFloat(_SL("Normal bias"), &ddgi.normalBias, 0.0f, D::kMaxNormalBias, "%.3f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Offsets the receiver along its normal by a fraction of the probe spacing."));
        numeric_edit::SliderFloat(_SL("View Bias"), &ddgi.viewBias, 0.0f, D::kMaxViewBias, "%.3f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Offsets probe sampling toward the camera. 0 disables this offset."));
        numeric_edit::SliderFloat(_SL("GI Intensity"), &ddgi.intensity, 0.0f, D::kMaxIntensity, "%.2f", clamp);
        ImGui::Checkbox(_SL("Probe Relocation"), &ddgi.relocation);
        if (ImGui::Checkbox(_SL("Probe Visualization"), &ddgi.showProbes) && ddgi.showProbes)
            ddgi.showLocalUpdates = false;
        if (ddgi.showProbes) {
            ImGui::Checkbox(_SL("Show inactive and pending"), &ddgi.showInactive);
            ImGui::TextWrapped("%s", _SL("Cyan = active, orange = relocated, red = inactive, gray = pending."));
            if (status.nearCount) ImGui::TextWrapped("%s", _SL("White rings mark near-grid probes."));
        }

        if (ImGui::TreeNode(_SL("Advanced DDGI Settings"))) {
            PushRenderFieldWidth(_SL("Surface clearance"));
            if (ddgi.autoBounds) ImGui::Checkbox(_SL("Adapt to large scenes"), &ddgi.adaptLargeScenes);
            if (automaticNear)
                ImGui::TextWrapped("%s", _SL("Large scene. The near grid tracks the player in follow mode and the camera in other views."));
            else
                ImGui::Checkbox(_SL("Camera-following near grid"), &ddgi.nearField);
            if (automaticNear || ddgi.nearField) {
                if (!automaticNear)
                    ImGui::TextWrapped("%s", _SL("The near grid follows the camera inside the fixed grid. Both grids use the same XYZ counts."));
                numeric_edit::SliderFloat(_SL("Near spacing"), &ddgi.nearScale, D::kMinNearScale, D::kMaxNearScale, "%.2f x", clamp);
                ImGui::SetItemTooltip("%s", automaticNear ? _SL("The spacing multiplier uses at most 8 world units per axis.")
                    : _SL("Spacing relative to the fixed grid. Smaller values concentrate probes closer to the camera."));
                numeric_edit::SliderFloat(_SL("Near budget share"), &ddgi.nearBudget, D::kMinNearBudget, D::kMaxNearBudget, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Fraction of updates reserved for the near grid. Set 0.50 to split the budget equally."));
            }
            if (ddgi.relocation) {
                numeric_edit::SliderFloat(_SL("Surface clearance"), &ddgi.clearance, D::kMinClearance, D::kMaxClearance, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Target distance from surfaces as a fraction of the smallest probe spacing."));
            }
            ImGui::Checkbox(_SL("Classify probes"), &ddgi.classification);
            ImGui::SetItemTooltip("%s", _SL("Inactive probes skip lighting rays and contribute no irradiance."));
            ImGui::Checkbox(_SL("Multiple diffuse bounces"), &ddgi.multiBounce);
            if (ddgi.multiBounce) {
                numeric_edit::SliderFloat(_SL("Bounce feedback"), &ddgi.feedback, 0.0f, D::kMaxFeedback, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Controls how much cached indirect light returns at the next bounce."));
            }
            ImGui::Checkbox(_SL("Fast response"), &ddgi.fastResponse);
            ImGui::SetItemTooltip("%s", _SL("Reduce history weight after changes to lights, emissive materials or geometry."));
            if (ddgi.fastResponse) {
                ImGui::Checkbox(_SL("Rapid relight"), &ddgi.rapidRelight);
                ImGui::SetItemTooltip("%s", _SL("Reduce color left by previous bounces after abrupt lighting changes."));
            }
            ImGui::Checkbox(_SL("Adaptive probe updates"), &ddgi.adaptiveUpdates);
            ImGui::SetItemTooltip("%s", _SL("Pause tracing when probes converge and resume when the scene changes."));
            if (ddgi.adaptiveUpdates) {
                float percent = 100.0f * ddgi.convergenceThreshold;
                const auto* saved = scene_numeric_baseline::Render();
                const float savedPercent = saved ? 100.0f * saved->ddgi.convergenceThreshold : 0.0f;
                const numeric_edit::BaselineScope baseline(percent, saved ? &savedPercent : nullptr);
                if (numeric_edit::SliderFloat(_SL("Convergence (%)"), &percent, 100.0f * D::kMinConvergence,
                        100.0f * D::kMaxConvergence, "%.2f%%", clamp))
                    ddgi.convergenceThreshold = numeric_edit::WasRestored() && saved ? saved->ddgi.convergenceThreshold : percent / 100.0f;
                ImGui::SetItemTooltip("%s", _SL("Lower thresholds require smaller relative changes before tracing pauses."));
            }
            numeric_edit::SliderFloat(_SL("Visibility power"), &ddgi.visibilityPower, D::kMinVisibilityPower, D::kMaxVisibilityPower, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Higher values reduce light leaks but can darken corners."));
            numeric_edit::SliderFloat(_SL("Radiance clamp"), &ddgi.radianceClamp, D::kMinRadianceClamp, D::kMaxRadianceClamp, "%.1f", clamp);
            DrawGiSkySettings(ddgi, render, overrides);
            if (ImGui::Checkbox(_SL("Show DDGI only"), &ddgi.indirectOnly) && ddgi.indirectOnly)
                ddgi.skyOnly = ddgi.skyOcclusion = false;
            if (ImGui::Button(_SL("Clear DDGI history"))) ++editor.ddgiResetSequence;
            ImGui::PopItemWidth();
            ImGui::TreePop();
        }
        ImGui::PopItemWidth();
    }

    static void DrawEmitterStatus(const DdgiSettings& ddgi, const DdgiStatus& status, bool independent) {
        ImGui::TextWrapped(_SL("Sampled static emitters  %u"), status.emitterCount);
        if (!status.emitterCount && (status.active || (independent && status.message.empty()))) ImGui::TextWrapped("%s", _SL("No eligible static emitters found."));
        const bool showRestir = independent ? ddgi.restirDi || status.restirActive || status.restirFallback
                                            : status.emitterCount && ddgi.restirDi;
        if (!showRestir) return;
        if (status.restirFallback)
            ImGui::TextWrapped("%s", _SL("ReSTIR DI unavailable. Using legacy sampling."));
        else if (status.restirActive) {
            ImGui::TextWrapped("%s", _SL("ReSTIR DI active"));
            if (ddgi.restirHistory)
                ImGui::TextWrapped("%s", status.restirHistoryValid
                    ? _SL("ReSTIR history valid") : _SL("ReSTIR history not ready"));
        } else {
            ImGui::TextWrapped("%s", _SL("ReSTIR DI inactive"));
        }
        ImGui::TextWrapped(_SL("ReSTIR DI memory %.2f MiB"), static_cast<double>(status.restirBytes) / (1024.0 * 1024.0));
    }

    static void DrawDirectEmitters(RenderSettings& render, const RenderCapabilities& capabilities, bool defaultView) {
        const bool available = render.path == RenderPath::Deferred && defaultView && capabilities.rayQueryEnabled;
        if (!available) ImGui::TextWrapped("%s", _SL("Requires Deferred Default view and Ray Query."));
        ImGui::BeginDisabled(!available);
        if (ImGui::Checkbox(_SL("Independent emitters"), &render.independentEmitters) && !render.independentEmitters) {
            // Keep the selected independent method for the next activation.
            render.emitterOnly = render.localVisibilityOnly = false;
        }
        if (render.independentEmitters) {
            ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Emitter intensity")));
            numeric_edit::SliderFloat(_SL("Emitter intensity"), &render.emitterIntensity, 0.f, 4.f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (render.unifiedDi) ImGui::SetItemTooltip("%s", _SL("Scales static emitters only. Point lights and spotlights keep their intensity."));
            if (ImGui::Checkbox(render.unifiedDi ? _SL("Unified lighting only") : _SL("Emitter lighting only"), &render.emitterOnly) && render.emitterOnly)
                render.localVisibilityOnly = false;
            DrawEmitterSampling(render);
        }
        ImGui::EndDisabled();
        if (!render.independentEmitters) return;
        if (UsesRtgi(render) && render.rtgi.Guided() && render.rtgi.sampleEmitters)
            ImGui::TextWrapped("%s", _SL("Only explicit sampling handles indexed emitters. RTGI guidance settings are preserved."));
        const auto& status = capabilities.emitters;
        if (render.unifiedDi) {
            ImGui::TextWrapped("%s", status.unifiedActive ? _SL("Unified DI active") :
                status.restirActive ? _SL("No local lights. Sampling static emitters only.") : _SL("Unified DI inactive"));
            ImGui::TextWrapped(_SL("Active point lights: %u, spotlights: %u"),
                status.unifiedActive ? status.pointCount : 0u, status.unifiedActive ? status.spotCount : 0u);
        }
        if (!render.unifiedDi)
            ImGui::TextWrapped("%s", status.active ? _SL("Emitter lighting active") : _SL("Emitter lighting inactive"));
        DrawEmitterStatus(render.IndependentEmitterSettings(), status, true);
        if (!status.message.empty()) ImGui::TextWrapped("%s", _SL(status.message.c_str()));
    }

    static void DrawDdgiStatus(const DdgiSettings& ddgi, const DdgiStatus& status, bool independent) {
        if (status.active && ImGui::TreeNode(_SL("Probe Status"))) {
            ImGui::TextWrapped("%s", status.sleeping
                ? _SL("Probes converged. Tracing is paused. Compositing continues with cached lighting.")
                : status.responding ? _SL("Updating lighting") : _SL("Updating probes"));
            if (ddgi.skinnedOcclusion) {
                ImGui::TextWrapped(_SL("DDGI skinned draws %u"), status.skinnedDraws);
                ImGui::TextWrapped(_SL("Pose updates %u"), status.skinnedUpdated);
                if (status.skinnedFallback)
                    ImGui::TextWrapped("%s", _SL("Remaining pose updates will use the regular sweep."));
            }
            if (status.driftReady)
                ImGui::TextWrapped(_SL("Mean relative probe change %.2f%%"), 100.0 * status.drift);
            else if (ddgi.adaptiveUpdates)
                ImGui::TextWrapped("%s", _SL("Measuring relative probe change..."));
            ImGui::TextWrapped(_SL("Probes processed %u / %u   Updated %u"), status.valid, status.probeCount, status.updated);
            if (ddgi.schedule == DdgiSchedule::LocalPriority) {
                ImGui::TextWrapped(_SL("Local updates %u   Prioritized %u"), status.localUpdated, status.prioritized);
                ImGui::TextWrapped(_SL("Waiting %u   Oldest %u frames"), status.localPending, status.oldestPending);
                ImGui::TextWrapped(_SL("Local placement checks %u   CPU %.1f us"), status.placementChecks, status.scheduleUs);
                ImGui::TextWrapped(_SL("Sweep cursor %u / %u"), status.fixedCursor, status.probeCount - status.nearCount);
                if (status.nearCount)
                    ImGui::TextWrapped(_SL("Near cursor %u / %u"), status.nearCursor, status.nearCount);
                if (status.fullPlacement) ImGui::TextWrapped("%s", _SL("Rechecking placement across the grid."));
            }
            if (status.nearCount) {
                ImGui::TextWrapped(_SL("Fixed grid %u / %u   Updated %u"), status.valid - status.nearValid,
                    status.probeCount - status.nearCount, status.updated - status.nearUpdated);
                ImGui::TextWrapped(_SL("Near grid %u / %u   Updated %u"), status.nearValid, status.nearCount, status.nearUpdated);
                ImGui::TextWrapped(_SL("New near probes this frame %u"), status.scrolled);
                ImGui::TextWrapped(_SL("Near spacing XYZ  %.2f / %.2f / %.2f"),
                    status.nearSpacing[0], status.nearSpacing[1], status.nearSpacing[2]);
            }
            if (!independent) {
                if (ddgi.UsesExplicitEmitters(status.largeScene)) DrawEmitterStatus(ddgi, status, false);
                else ImGui::TextWrapped("%s", _SL("Explicit static emitter sampling is off."));
            }
            if (status.statsReady) {
                ImGui::TextWrapped(_SL("Relocated %u   Inactive %u"), status.relocated, status.inactive);
                ImGui::TextWrapped(_SL("Probe rays %u   Placement rays %u"), status.rayCount, status.placementRays);
                ImGui::SetItemTooltip("%s", _SL("GPU counts arrive a few frames later and exclude shadow rays."));
            } else {
                ImGui::TextWrapped("%s", _SL("Waiting for GPU probe counts..."));
            }
            ImGui::TextWrapped(_SL("DDGI memory %.2f MiB"), static_cast<double>(status.bytes) / (1024.0 * 1024.0));
            ImGui::TreePop();
        }
    }

    static void DrawSharedRaySettings(RenderSettings& render, EditorState& editor,
        const RenderCapabilities& capabilities) {
        const auto& stats = capabilities.rayQuery;
        auto& settings = render.reflections;
        if (!capabilities.rayQueryEnabled)
            ImGui::TextWrapped("%s", _SL("Vulkan Ray Query is unavailable on the current device."));

        ImGui::SeparatorText(_SL("Shared RT geometry budget"));
        ImGui::Checkbox(_SL("Shared RT alpha test"), &render.rayAlphaTest);
        ImGui::SetItemTooltip("%s", _SL("Use one mask for DDGI, RTGI, RT reflections, contact shadows and ray diagnostics."));
        if (render.rayAlphaTest && !stats.cutoutMessage.empty())
            ImGui::TextWrapped("%s", _SL(stats.cutoutMessage.c_str()));
        ImGui::Checkbox(_SL("Refit TLAS"), &settings.refitTlas);
        ImGui::SetItemTooltip("%s", _SL("Update the top level when its layout is stable. Disable to compare against a full build."));
        const char* budgetLabel = _SL("Skin triangle budget");
        ImGui::SetNextItemWidth(RenderSettingWidth(budgetLabel));
        numeric_edit::SliderInt(budgetLabel, &settings.skinnedBudget, ReflectionSettings::kMinSkinTriangles,
            ReflectionSettings::kMaxSkinTriangles, "%d", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("DDGI, RTGI, reflections and contact shadows share one triangle budget and TLAS."));
        if (!stats.skinMessage.empty()) ImGui::TextWrapped("%s", _SL(stats.skinMessage.c_str()));

        ImGui::SeparatorText(_SL("Ray Query diagnostics"));
        const char* views[] = {_SL("Off"), _SL("Hit distance"), _SL("Geometric normals"),
            _SL("Instance IDs"), _SL("Panorama")};
        static_assert(IM_ARRAYSIZE(views) == static_cast<int>(RayQueryView::Panorama) + 1);
        int view = static_cast<int>(editor.rayQueryView);
        ImGui::BeginDisabled(!capabilities.rayQueryEnabled);
        ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Ray view")));
        if (ImGui::Combo(_SL("Ray view"), &view, views, IM_ARRAYSIZE(views)))
            editor.rayQueryView = static_cast<RayQueryView>(view);
        ImGui::EndDisabled();

        if (!capabilities.rayQueryEnabled) return;
        ImGui::SetItemTooltip("%s", _SL("This view uses shared RT alpha testing and the character geometry requested by DDGI or reflections."));
        ImGui::TextWrapped("%s", _SL("Requires Default shading. The ray view is not saved with the scene."));
        if (view > 0 && view < IM_ARRAYSIZE(views)) {
            static constexpr const char* hints[] = {"", "Hits fade from yellow to blue as distance increases.",
                "World-space triangle normals map X/Y/Z to R/G/B.",
                "Colors are assigned by entity ID.",
                "Panorama shows normals from the camera position along fixed world directions."};
            static_assert(IM_ARRAYSIZE(hints) == IM_ARRAYSIZE(views));
            ImGui::TextWrapped("%s", _SL("Ray view pauses ray-traced lighting. Select Off to resume."));
            ImGui::TextWrapped("%s", _SL(hints[view]));
        }
        if (!stats.message.empty())
            ImGui::TextWrapped("%s", _SL(stats.message.c_str()));
        else
            ImGui::TextUnformatted(stats.active ? _SL("Ray Query active") : _SL("Ray Query inactive"));
        if (!stats.active || !ImGui::CollapsingHeader(_SL("Acceleration structures"))) return;

        ImGui::TextWrapped(_SL("BLAS %u   TLAS instances %u   Skipped %u"),
            stats.blasCount, stats.instanceCount, stats.skippedCount + stats.skippedSkins);
        ImGui::TextWrapped(_SL("Triangles %llu   AS memory %.2f MiB"),
            static_cast<unsigned long long>(stats.triangleCount), static_cast<double>(stats.bytes) / (1024.0 * 1024.0));
        ImGui::TextWrapped(_SL("Builds   BLAS %llu   TLAS %llu"),
            static_cast<unsigned long long>(stats.blasBuilds), static_cast<unsigned long long>(stats.tlasBuilds));
        ImGui::TextWrapped(_SL("TLAS upload %.2f KiB of %.2f KiB"),
            double(stats.tlasUploadBytes) / 1024., double(stats.instanceCount) * sizeof(VkAccelerationStructureInstanceKHR) / 1024.);
        ImGui::TextWrapped(_SL("Skinned draws %u, triangles %u, skipped %u"),
            stats.skinnedInstances, stats.skinnedTriangles, stats.skippedSkins);
        ImGui::TextWrapped(_SL("Dynamic RT %.2f MiB, BLAS/TLAS updates %llu/%llu"),
            double(stats.skinnedBytes) / 1048576., static_cast<unsigned long long>(stats.blasUpdates),
            static_cast<unsigned long long>(stats.tlasUpdates));
        if (render.rayAlphaTest)
            ImGui::TextWrapped(_SL("Masked draws %u, maps %u, %.2f MiB"),
                stats.cutoutInstances, stats.cutoutMaps, double(stats.cutoutBytes) / 1048576.);
    }

    static void DrawContactShadowSettings(RenderSettings& render, const EditorState& editor,
        const RenderCapabilities& capabilities) {
        using C = ContactShadowSettings;
        auto& s = render.contactShadows;
        const auto& status = capabilities.contactShadows;
        ImGui::PushID("SunContact");
        const char* modes[]{_SL("Cascaded shadow maps (CSM)"), _SL("CSM + RT contact shadows")};
        int mode = static_cast<int>(s.mode);
        ImGui::TextUnformatted(_SL("Main directional shadows"));
        ImGui::SetNextItemWidth(-1.f);
        if (ImGui::Combo("##SunShadowMode", &mode, modes, IM_ARRAYSIZE(modes))) {
            s.mode = static_cast<DirectionalShadowMode>(mode);
            s.showMask = false;
        }
        if (s.mode == DirectionalShadowMode::Hybrid) {
            if (render.path != RenderPath::Deferred || !capabilities.rayQueryEnabled)
                ImGui::TextWrapped("%s", _SL("Using CSM. Contact shadows require Deferred rendering and Vulkan Ray Query."));
            else if (editor.rayQueryView != RayQueryView::Off)
                ImGui::TextWrapped("%s", _SL("Set Ray view to Off to see contact shadows."));
            else if (!status.message.empty())
                ImGui::TextWrapped("%s", _SL(status.message.c_str()));
            else if (!status.active)
                ImGui::TextWrapped("%s", _SL("Inactive. Check the main sun, shadow strength and Default shading."));
            else
                ImGui::TextWrapped(_SL("Sun contact rays up to %u x %u"), status.width, status.height);
            constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
            ImGui::PushItemWidth(RenderSettingWidth(_SL("Contact ray length")));
            numeric_edit::SliderFloat(_SL("Contact strength"), &s.strength, 0.f, 1.f, "%.2f", clamp);
            numeric_edit::SliderFloat(_SL("Contact ray length"), &s.rayLength, C::kMinLength, C::kMaxLength, "%.3f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Maximum blocker distance towards the sun, in scene units."));
            numeric_edit::SliderFloat(_SL("Contact range"), &s.maxDistance, C::kMinDistance, C::kMaxDistance, "%.1f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Fade back to CSM over the last quarter of this camera distance."));
            numeric_edit::SliderFloat(_SL("Contact bias"), &s.normalBias, C::kMinBias, C::kMaxBias, "%.4f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Offset along the surface normal. A large bias separates shadows from their casters."));
            ImGui::PopItemWidth();
            ImGui::Checkbox(_SL("Half-resolution contacts"), &s.halfResolution);
            ImGui::Checkbox(_SL("Skinned contact casters"), &s.skinned);
            ImGui::SetItemTooltip("%s", _SL("DDGI, reflections and contact shadows share one triangle budget and TLAS."));
            ImGui::Checkbox(_SL("Show contact mask"), &s.showMask);
            ImGui::SetItemTooltip("%s", _SL("White marks short-ray occlusion before combining with CSM."));
            if (ImGui::Button(_SL("Reset contacts"))) s = C{.mode = DirectionalShadowMode::Hybrid};
        }
        ImGui::PopID();
    }

    static void DrawReflectionSettings(RenderSettings& render, const EditorState& editor,
        const RenderCapabilities& capabilities) {
        using R = ReflectionSettings;
        auto& settings = render.reflections;
        ImGui::Checkbox(_SL("Enable reflections"), &render.ssrEnabled);
        if (!render.ssrEnabled) {
            settings.debug = ReflectionDebug::Off;
            return;
        }

        const char* modes[] = {"SSR", _SL("Hybrid SSR + RT"), _SL("Ray Traced")};
        static_assert(IM_ARRAYSIZE(modes) == static_cast<int>(ReflectionMode::RayTraced) + 1);
        int mode = static_cast<int>(settings.mode);
        ImGui::TextUnformatted(_SL("Reflection Mode"));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("##ReflectionMode", &mode, modes, IM_ARRAYSIZE(modes))) {
            settings.mode = static_cast<ReflectionMode>(mode);
            if (settings.mode == ReflectionMode::Ssr) settings.debug = ReflectionDebug::Off;
        }
        ImGui::SetItemTooltip("%s", _SL("Hybrid keeps screen-space hits and traces missing reflections. Ray Traced skips SSR."));
        if (settings.mode == ReflectionMode::Ssr) return;

        const auto& status = capabilities.reflections;
        if (render.path != RenderPath::Deferred || !capabilities.rayQueryEnabled)
            ImGui::TextWrapped("%s", _SL("Using SSR. Ray-traced reflections require Deferred rendering and Vulkan Ray Query."));
        else if (editor.rayQueryView != RayQueryView::Off)
            ImGui::TextWrapped("%s", _SL("Set Ray view to Off to see ray-traced reflections."));
        else if (!status.message.empty())
            ImGui::TextWrapped("%s", _SL(status.message.c_str()));
        else if (status.active)
            ImGui::TextWrapped("%s", _SL("Ray-traced reflections active"));

        ImGui::PushID("ReflectionSettings");
        const char* techniques[] = {_SL("Legacy"), _SL("Stable mirror"), _SL("GGX glossy"), _SL("Stabilized GGX")};
        static_assert(IM_ARRAYSIZE(techniques) == static_cast<int>(ReflectionTechnique::StabilizedGgx) + 1);
        int technique = static_cast<int>(settings.technique);
        ImGui::TextUnformatted(_SL("RT technique"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::Combo("##Technique", &technique, techniques, IM_ARRAYSIZE(techniques))) {
            settings.technique = static_cast<ReflectionTechnique>(technique);
            settings.debug = ReflectionDebug::Off;
        }
        ImGui::SetItemTooltip("%s", _SL("Stabilized GGX accumulates noisy reflections over time and reacts to motion."));
        ImGui::Checkbox(_SL("Skinned reflections"), &settings.skinned);
        ImGui::SetItemTooltip("%s", _SL("Trace animated meshes off screen. Adjust the shared triangle budget in Ray Query."));
        ImGui::Checkbox(_SL("Half-resolution RT"), &settings.halfResolution);
        ImGui::SetItemTooltip("%s", _SL("Trace at half width and height. SSR keeps its original resolution."));
        ImGui::PushItemWidth(std::min(RenderSettingWidth(_SL("Reflection strength")),
            RenderSettingWidth(_SL("Hybrid SSR steps"))));
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        numeric_edit::SliderFloat(_SL("Max roughness"), &settings.maxRoughness, R::kMinRoughness, R::kMaxRoughness, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Skip reflection rays on surfaces rougher than this value."));
        numeric_edit::SliderFloat(_SL("Ray distance"), &settings.maxDistance, R::kMinDistance, R::kMaxDistance, "%.1f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Maximum reflection ray length in scene units."));
        numeric_edit::SliderFloat(_SL("Reflection strength"), &settings.strength, 0.f, R::kMaxStrength, "%.2f", clamp);
        const bool advanced = settings.technique != ReflectionTechnique::Legacy;
        if (advanced) {
            if (settings.mode == ReflectionMode::Hybrid)
                numeric_edit::SliderInt(_SL("Hybrid SSR steps"), &settings.hybridSteps, R::kMinSteps, R::kMaxSteps, "%d", clamp);
            if (settings.Glossy()) {
                numeric_edit::SliderFloat(_SL("Mirror roughness"), &settings.mirrorRoughness, 0.f, R::kMaxMirror, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Below this roughness the ray follows the exact mirror direction."));
            }
            constexpr auto sectionFlags = ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (ImGui::TreeNodeEx(_SL("Hit shading"), sectionFlags)) {
                const char* quality[] = {_SL("Proxy (16)"), _SL("Balanced (128)"), _SL("High (512)"), _SL("Native mips")};
                static_assert(IM_ARRAYSIZE(quality) == static_cast<int>(ReflectionMaterial::Native) + 1);
                int material = static_cast<int>(settings.material);
                ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Hit material")));
                if (ImGui::Combo(_SL("Hit material"), &material, quality, IM_ARRAYSIZE(quality)))
                    settings.material = static_cast<ReflectionMaterial>(material);
                if (settings.material != ReflectionMaterial::Proxy) {
                    ImGui::Checkbox(_SL("Hit normal maps"), &settings.normalMaps);
                    ImGui::BeginDisabled(render.rayAlphaTest);
                    ImGui::Checkbox(_SL("RT alpha test"), &settings.alphaTest);
                    ImGui::EndDisabled();
                    if (render.rayAlphaTest) ImGui::TextWrapped("%s", _SL("Shared RT alpha test takes priority."));
                    else ImGui::SetItemTooltip("%s", _SL("Test masked cutouts on reflected rays. Can increase traversal time."));
                }
            }
            if (status.active && !status.textured && settings.material != ReflectionMaterial::Proxy)
                ImGui::TextWrapped("%s", _SL("Texture indexing unavailable or over budget. Using proxy maps."));
            if (ImGui::TreeNodeEx(_SL("Reflection filters"), sectionFlags)) {
                ImGui::Checkbox(_SL("RT spatial filter"), &settings.spatial);
                if (settings.spatial)
                    numeric_edit::SliderFloat(_SL("RT filter strength"), &settings.spatialStrength, 0.f, 1.f, "%.2f", clamp);
                ImGui::Checkbox(_SL("RT temporal filter"), &settings.temporal);
                if (settings.temporal && !settings.Stabilized())
                    numeric_edit::SliderInt(_SL("RT history frames"), &settings.historyFrames, R::kMinHistory, R::kMaxHistory, "%d", clamp);
                if (settings.Stabilized()) {
                    ImGui::BeginDisabled(!settings.temporal);
                    numeric_edit::SliderInt(_SL("Stable history limit"), &settings.stableHistory, R::kMinHistory, R::kMaxStableHistory, "%d", clamp);
                    ImGui::SetItemTooltip("%s", _SL("Longer histories smooth stationary glossy reflections. Moving surfaces use shorter histories."));
                    numeric_edit::SliderFloat(_SL("History clip sigma"), &settings.historySigma, R::kMinSigma, R::kMaxSigma, "%.2f", clamp);
                    ImGui::SetItemTooltip("%s", _SL("Lower values reject past highlights faster. Higher values reduce flicker."));
                    numeric_edit::SliderFloat(_SL("RT motion response"), &settings.motionResponse, 0.f, 1.f, "%.2f", clamp);
                    ImGui::SetItemTooltip("%s", _SL("Increase to shorten trails during motion, at the cost of more noise."));
                    if (settings.mode == ReflectionMode::Hybrid) {
                        numeric_edit::SliderFloat(_SL("SSR transition"), &settings.screenStability, 0.f, 1.f, "%.2f", clamp);
                        ImGui::SetItemTooltip("%s", _SL("Accumulate partial screen hits with ray hits on glossy surfaces. Zero keeps live SSR."));
                    }
                    ImGui::EndDisabled();
                    if (ImGui::Button(_SL("Reset stabilization"))) {
                        const R defaults;
                        settings.stableHistory = defaults.stableHistory;
                        settings.historySigma = defaults.historySigma;
                        settings.motionResponse = defaults.motionResponse;
                        settings.screenStability = defaults.screenStability;
                    }
                }
                if (status.active && status.filterBytes)
                    ImGui::TextWrapped(_SL("RT filter %.1f MiB, %u textures"), double(status.filterBytes) / 1048576., status.textureCount);
            }
        }
        ImGui::PopItemWidth();
        const char* views[] = {_SL("Off"), _SL("Reflection source"), _SL("RT hit distance"),
            _SL("Raw RT"), _SL("Filtered RT"), _SL("RT history length"), _SL("RT history rejection"),
            _SL("Combined hit radiance"), _SL("Skinned RT hits")};
        static_assert(IM_ARRAYSIZE(views) == static_cast<int>(ReflectionDebug::Skinned) + 1);
        const int viewCount = !advanced ? static_cast<int>(ReflectionDebug::Raw)
            : settings.skinned ? IM_ARRAYSIZE(views) : static_cast<int>(ReflectionDebug::Skinned);
        int view = static_cast<int>(settings.debug);
        if (view >= viewCount) {
            settings.debug = ReflectionDebug::Off;
            view = static_cast<int>(settings.debug);
        }
        ImGui::BeginDisabled(!status.active && settings.debug == ReflectionDebug::Off);
        ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Reflection debug")));
        if (ImGui::Combo(_SL("Reflection debug"), &view, views, viewCount))
            settings.debug = static_cast<ReflectionDebug>(view);
        ImGui::EndDisabled();
        if (status.active && settings.debug == ReflectionDebug::Source)
            ImGui::TextWrapped("%s", _SL("Cyan shows SSR, orange shows RT, blue shows IBL and black marks excluded pixels."));
        if (status.active && settings.debug == ReflectionDebug::Combined)
            ImGui::TextWrapped("%s", _SL("Screen and ray hits before material response. Environment misses are black."));
        if (status.active && settings.debug == ReflectionDebug::Skinned)
            ImGui::TextWrapped("%s", _SL("Green shows stationary skinned hits, yellow and red show increasing motion. SSR hits are excluded."));
        if (status.active && settings.debug == ReflectionDebug::HitDistance)
            ImGui::TextWrapped("%s", _SL("Yellow is near, blue is far. Only ray-traced hits are shown."));
        if (status.active && settings.debug == ReflectionDebug::Rejection)
            ImGui::TextWrapped("%s", _SL("Red starts a new history. Green reuses a previous ray. Black skips RT."));
        if (status.active && settings.debug == ReflectionDebug::History)
            ImGui::TextWrapped("%s", _SL("Brighter pixels have accumulated more frames."));
        ImGui::PopID();
    }

    static void DrawScreenSpaceGiSettings(RenderSettings& render, const RenderOverrides& overrides) {
        using S = ScreenSpaceGiSettings;
        auto& gi = render.ssgi;
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        PushRenderFieldWidth(_SL("SSGI steps per side"));
        numeric_edit::SliderFloat(_SL("GI Intensity"), &gi.intensity, 0.0f, S::kMaxIntensity, "%.2f", clamp);
        numeric_edit::SliderFloat(_SL("SSGI radius"), &gi.radius, 0.5f, S::kMaxRadius, "%.1f", clamp);
        if (gi.method == ScreenSpaceGiMethod::VisibilitySlices) {
            numeric_edit::SliderInt(_SL("SSGI slices"), &gi.sliceCount, S::kMinSliceCount, S::kMaxSliceCount, "%d", clamp);
            numeric_edit::SliderInt(_SL("SSGI steps per side"), &gi.sliceSteps, S::kMinSliceSteps, S::kMaxSliceSteps, "%d", clamp);
            numeric_edit::SliderFloat(_SL("SSGI thickness"), &gi.thickness, S::kMinThickness, S::kMaxThickness, "%.1f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Estimated surface depth in scene units. Thicker samples cover wider angles but can soften occlusion details."));
        } else if (gi.method == ScreenSpaceGiMethod::RadianceCascades) {
            DrawRadianceCascadeSettings(gi.rc);
        } else {
            numeric_edit::SliderInt(_SL("SSGI rays"), &gi.rayCount, S::kMinRayCount, S::kMaxRayCount, "%d", clamp);
        }
        ImGui::PopItemWidth();
        if (ImGui::TreeNode(_SL("Sky Lighting"))) {
            DrawGiSkySettings(gi, render, overrides);
            ImGui::TreePop();
        }
        if (ImGui::Checkbox(_SL("Show SSGI only"), &gi.indirectOnly) && gi.indirectOnly)
            gi.skyOnly = gi.skyOcclusion = false;
    }

    static void DrawGiQuality(RenderSettings& render) {
        auto& lighting = render.giLighting;
        const bool fallback = render.rtgi.enabled;
        const char* qualities[]{_SL("Low"), _SL("Balanced"), _SL("High")};
        static_assert(IM_ARRAYSIZE(qualities) == static_cast<int>(GiQuality::High) + 1);
        int quality = static_cast<int>(lighting.quality);
        if (ImGui::Combo(fallback ? _SL("Fallback quality") : _SL("GI quality"), &quality, qualities, IM_ARRAYSIZE(qualities)))
            lighting.quality = static_cast<GiQuality>(quality);
        if (!ImGui::BeginItemTooltip()) return;
        ImGui::TextUnformatted(fallback
            ? _SL("Uses the shared GI quality for SSGI fallback. RTGI has its own sampling controls.")
            : _SL("Changes the sampling budget for both DDGI and SSGI. Gains stay the same."));
        const auto resolved = ResolveGiLighting(render);
        const auto& probes = resolved.ddgi;
        const auto& screen = resolved.ssgi;
        if (probes.enabled)
            ImGui::Text(_SL("DDGI budget   %d probes x %d rays per frame"), probes.probesPerFrame, probes.raysPerProbe);
        if (screen.enabled) {
            if (screen.method == ScreenSpaceGiMethod::VisibilitySlices)
                ImGui::Text(_SL("SSGI   %d slices, %d steps per side"), screen.sliceCount, screen.sliceSteps);
            else if (screen.method == ScreenSpaceGiMethod::RayMarch)
                ImGui::Text(_SL("SSGI   %d rays per sample"), screen.rayCount);
            else
                ImGui::Text(_SL("RC   %d cascades, %d base directions, %d steps"),
                    screen.rc.cascadeCount, screen.rc.baseDirections, screen.rc.steps);
        }
        ImGui::EndTooltip();
    }

    static void DrawRayGiStatus(const RenderSettings& render, const EditorState& editor,
        const RenderCapabilities& capabilities) {
        const bool rt = render.rtgi.enabled;
        if (editor.rayQueryView != RayQueryView::Off) {
            ImGui::TextWrapped("%s", rt ? _SL("Turn off Ray view to see RTGI.")
                                        : _SL("Ray Query diagnostics take priority. Set Ray view to Off to see DDGI."));
            return;
        }
        if (!capabilities.rayQueryEnabled) {
            ImGui::TextWrapped("%s", rt ? _SL("RTGI requires Deferred rendering and Vulkan Ray Query.")
                                        : _SL("DDGI requires Deferred rendering and Vulkan Ray Query."));
        } else if (rt ? capabilities.rtgi.active : capabilities.ddgi.active) {
            if (rt) {
                const auto& status = capabilities.rtgi;
                ImGui::TextWrapped(_SL("RTGI  %u x %u   Up to %llu GI rays per frame"),
                    status.width, status.height, static_cast<unsigned long long>(status.rayBudget));
                if (render.rtgi.Guided()) {
                    ImGui::TextWrapped(_SL("Skinned draws %u   Emitter proxies %u   Up to %llu extra rays"),
                        status.skinnedCount, status.emitterCount, static_cast<unsigned long long>(status.emitterRayBudget));
                    if (render.rtgi.Restir() && status.reservoirBytes)
                        ImGui::TextWrapped(_SL("ReSTIR GI reservoirs %.2f MiB"), double(status.reservoirBytes) / (1024. * 1024.));
                    if (render.rtgi.Hybrid()) {
                        ImGui::TextWrapped(_SL("Second bounce: up to %llu extra rays per frame, %.2f MiB VRAM"),
                            static_cast<unsigned long long>(status.secondBounceRayBudget), double(status.secondBounceBytes) / (1024. * 1024.));
                        if (status.secondBounceCountValid)
                            ImGui::TextWrapped(_SL("Last completed GPU frame: %u second-bounce rays"), status.secondBounceRays);
                        else
                            ImGui::TextWrapped("%s", _SL("Waiting for the GPU second-bounce ray count."));
                    }
                    if (status.emitterFallback)
                        ImGui::TextWrapped("%s", _SL("Light index unavailable. Using ordinary ray hits."));
                }
            } else {
                ImGui::TextDisabled("%s", _SL("DDGI active"));
            }
            return;
        } else {
            const auto& message = rt ? capabilities.rtgi.message : capabilities.ddgi.message;
            if (!message.empty()) ImGui::TextWrapped("%s", _SL(message.c_str()));
        }
        // The renderer reports ray activity, but no separate SSGI execution flag.
        if (rt)
            ImGui::TextWrapped("%s", render.rtgi.fallback ? _SL("RTGI inactive. SSGI fallback is enabled.")
                                                         : _SL("RTGI inactive. SSGI fallback is off."));
        else
            ImGui::TextWrapped("%s", render.ssgi.enabled ? _SL("DDGI inactive. SSGI fallback is enabled.")
                                                        : _SL("DDGI inactive. SSGI fallback is off."));
    }

    static void DrawRtgiGuidance(RtgiSettings& rt, bool independentEmitters) {
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        const char* views[]{_SL("Off"), _SL("Sun bounce"), _SL("Local light bounce"), _SL("Emissive bounce"),
            _SL("Luminance variance"), _SL("History length"), _SL("Ray distribution"), _SL("Character hits")};
        static_assert(IM_ARRAYSIZE(views) == static_cast<int>(RtgiDebug::Characters) + 1);
        int debug = int(rt.debug);
        if (ImGui::Combo(_SL("RTGI debug"), &debug, views, IM_ARRAYSIZE(views))) {
            rt.debug = RtgiDebug(debug);
            if (rt.Inspecting()) rt.bounceView = RtgiBounceView::Combined;
        }
        ImGui::SetItemTooltip("%s", _SL("Overrides GI debug for the active RTGI view only. Not saved."));
        if (rt.debug == RtgiDebug::Sampling)
            ImGui::TextWrapped("%s", _SL("Green traces GI. Blue reuses history. Cyan includes an emitter ray."));
        if (rt.Restir() && rt.debug == RtgiDebug::Sampling)
            ImGui::TextWrapped("%s", _SL("Yellow reuses a temporal path. Magenta reuses a neighbour. Red rejects a connection."));
        if (rt.debug == RtgiDebug::Characters)
            ImGui::TextWrapped("%s", _SL("Orange marks a character hit. Gray shows recently affected receivers."));
        else if (rt.debug == RtgiDebug::Variance)
            ImGui::TextWrapped("%s", _SL("Brighter pixels have more variation in the incoming light."));
        numeric_edit::SliderFloat(_SL("Variance filter"), &rt.varianceStrength, 0.f, 1.f, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Widen the spatial filter in noisy areas and keep more history on stable surfaces."));
        ImGui::Checkbox(_SL("Sample small emitters"), &rt.sampleEmitters);
        ImGui::SetItemTooltip("%s", independentEmitters
            ? _SL("Only explicit sampling handles indexed emitters. RTGI guidance settings are preserved.")
            : _SL("Guide one extra ray toward nearby static emitters. Ordinary hits still contribute."));
        const char* rates[]{"25%", "50%", "75%", "100%"};
        auto rate = [&](const char* label, int& quarters) {
            int i = quarters - 1;
            if (ImGui::Combo(label, &i, rates, IM_ARRAYSIZE(rates))) quarters = i + 1;
        };
        ImGui::BeginDisabled(!rt.sampleEmitters);
        rate(_SL("Emitter budget"), rt.emitterRate);
        numeric_edit::SliderInt(_SL("Light candidates"), &rt.emitterCandidates, 1, RtgiSettings::kMaxCandidates, "%d", clamp);
        ImGui::EndDisabled();
        ImGui::Checkbox(_SL("RTGI character occlusion"), &rt.skinnedOcclusion);
        ImGui::SetItemTooltip("%s", _SL("Include animated surfaces in sky and sun visibility. Uses the shared skin budget under Rays."));
        ImGui::BeginDisabled(!rt.skinnedOcclusion);
        ImGui::Checkbox(_SL("RTGI character bounce"), &rt.skinnedBounce);
        numeric_edit::SliderFloat(_SL("Motion response"), &rt.poseResponse, 0.f, 1.f, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Higher values shorten history near moving characters."));
        ImGui::EndDisabled();
        ImGui::Checkbox(_SL("Adaptive RTGI"), &rt.adaptive);
        ImGui::BeginDisabled(!rt.adaptive);
        rate(_SL("Stable pixel rate"), rt.stableRate);
        ImGui::SetItemTooltip("%s", _SL("Reduce samples on stable surfaces. New and noisy regions keep the full budget."));
        numeric_edit::SliderFloat(_SL("Noise threshold"), &rt.noiseThreshold,
            RtgiSettings::kMinNoise, RtgiSettings::kMaxNoise, "%.3f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Higher thresholds allow more pixels to reuse history."));
        ImGui::EndDisabled();
    }

    static void DrawHybridBounce(RtgiSettings& rt) {
        ImGui::Checkbox(_SL("Hybrid multi-bounce"), &rt.hybridBounce);
        ImGui::SetItemTooltip("%s", _SL("Trace a second bounce and automatically use the DDGI world cache."));
        if (!rt.Hybrid()) return;
        rt.cacheOnly = false;
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        PushRenderFieldWidth(_SL("Bounce 2 budget"));
        numeric_edit::SliderInt(_SL("Bounce 2 budget"), &rt.secondBounceBudget, 0, 100, "%d%%", clamp);
        ImGui::SetItemTooltip("%s", _SL("Percentage of trace pixels, independent of primary samples per pixel."));
        numeric_edit::SliderFloat(_SL("Bounce 2 history"), &rt.secondBounceHistory, 0.f, RtgiSettings::kMaxHistoryWeight, "%.2f", clamp);
        numeric_edit::SliderFloat(_SL("Bounce 2 gain"), &rt.secondBounceGain, 0.f, 2.f, "%.2f", clamp);
        const char* views[]{_SL("Combined"), _SL("First bounce"), _SL("Second bounce"), _SL("Cached light"),
            _SL("Traced light"), _SL("Ray budget"), _SL("Confidence"), _SL("History length")};
        static_assert(IM_ARRAYSIZE(views) == static_cast<int>(RtgiBounceView::History) + 1);
        int view = int(rt.bounceView);
        if (ImGui::Combo(_SL("Bounce view"), &view, views, IM_ARRAYSIZE(views))) {
            rt.bounceView = RtgiBounceView(view);
            if (rt.BounceInspecting()) rt.debug = RtgiDebug::Off;
        }
        ImGui::PopItemWidth();
    }

    static void DrawRtgiCache(RenderSettings& render, EditorState& editor, const DdgiStatus& cache) {
        auto& rt = render.rtgi;
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        if (rt.Hybrid()) {
            ImGui::TextWrapped("%s", _SL("DDGI world cache (automatic)"));
        } else {
            ImGui::Checkbox(_SL("DDGI world cache"), &rt.ddgiCache);
            ImGui::SetItemTooltip("%s", _SL("Look up indirect light at RTGI hits. The first bounce and primary sky stay with RTGI."));
            if (!rt.ddgiCache) return;
        }
        PushRenderFieldWidth(_SL("Probes per frame"));
        numeric_edit::SliderFloat(_SL("Cache strength"), &rt.cacheStrength, 0.f, 1.f, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Scales only the light returned by probes. Zero stops cache updates and lookups."));
        numeric_edit::SliderInt(_SL("Probes per frame"), &rt.cacheProbesPerFrame,
            DdgiSettings::kMinBudget, RtgiSettings::kMaxCacheBudget, "%d", clamp);
        numeric_edit::SliderInt(_SL("Rays per probe"), &rt.cacheRaysPerProbe,
            DdgiSettings::kMinRays, DdgiSettings::kMaxRays, "%d", clamp);
        numeric_edit::SliderFloat(_SL("Cache feedback"), &rt.cacheFeedback, 0.f, DdgiSettings::kMaxFeedback, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Controls further bounces inside the probe grid. Zero keeps the first cached bounce."));
        ImGui::PopItemWidth();
        const auto resolved = ResolveRtgiCache(render);
        if (!resolved.enabled) {
            ImGui::TextWrapped("%s", _SL("Cache paused. Raise cache strength and bounce gain to resume."));
            return;
        }
        if (!rt.Hybrid()) {
            ImGui::Checkbox(_SL("Show cache only"), &rt.cacheOnly);
            ImGui::SetItemTooltip("%s", _SL("Show light returned at RTGI hits after the usual filtering. Overrides other GI views until unchecked."));
        }
        if (rt.cacheOnly) {
            PushRenderFieldWidth(_SL("Preview EV"));
            numeric_edit::SliderInt(_SL("Preview EV"), &rt.cachePreviewEv, 0, RtgiSettings::kMaxCachePreviewEv, "+%d", clamp);
            ImGui::SetItemTooltip("%s", _SL("Brightens only the cache preview. Each stop doubles the display gain."));
            ImGui::PopItemWidth();
        }
        if (ImGui::Button(_SL("Clear cache history"))) ++editor.ddgiResetSequence;
        ImGui::TextWrapped(_SL("Cache budget up to %d probe rays per frame, plus visibility tests."),
            resolved.probesPerFrame * resolved.raysPerProbe);
        if (cache.active)
            ImGui::TextWrapped(_SL("Probes %u/%u   Updated %u   %.1f MiB"),
                cache.valid, cache.probeCount, cache.updated, double(cache.bytes) / (1024.0 * 1024.0));
        else if (!cache.message.empty()) {
            ImGui::TextWrapped("%s", rt.Hybrid() ? _SL("DDGI cache unavailable.") : _SL("Cache unavailable. Using single-bounce RTGI."));
            ImGui::TextWrapped("%s", cache.message.c_str());
        }
    }

    static void DrawRtgiSettings(RenderSettings& render, EditorState& editor, const DdgiStatus& cache,
        const char* const* screenMethods, int screenMethodCount) {
        using R = RtgiSettings;
        auto& rt = render.rtgi;
        ImGui::SeparatorText(_SL("RTGI settings"));
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        PushRenderFieldWidth(_SL("Samples per pixel"));
        const char* techniques[]{_SL("Classic (11.1)"), _SL("Variance guided (11.4)"), _SL("ReSTIR GI")};
        int technique = int(rt.technique);
        if (ImGui::Combo(_SL("RTGI technique"), &technique, techniques, IM_ARRAYSIZE(techniques)))
            rt.technique = RtgiTechnique(technique);
        if (rt.Restir())
            ImGui::SetItemTooltip("%s", _SL("Reuse diffuse bounce paths from nearby pixels in the previous frame. Recheck the selected connection."));
        if (rt.Guided()) DrawRtgiGuidance(rt, render.independentEmitters);
        ImGui::Checkbox(_SL("Half-resolution RTGI"), &rt.halfResolution);
        ImGui::SetItemTooltip("%s", _SL("Trace at half width and height. Full resolution can use four times as many rays."));
        if (rt.halfResolution) {
            const char* modes[]{_SL("Bilateral (legacy)"), _SL("Geometry aware (11.5)")};
            int mode = rt.geometryUpsampling ? 1 : 0;
            if (ImGui::Combo(_SL("RTGI upsampling"), &mode, modes, IM_ARRAYSIZE(modes)))
                rt.geometryUpsampling = mode == 1;
            ImGui::SetItemTooltip("%s", _SL("Recover missing indirect light on grazing surfaces using pairs of samples on the same plane."));
            if (rt.geometryUpsampling) {
                numeric_edit::SliderFloat(_SL("Plane tolerance"), &rt.planeTolerance,
                    R::kMinPlaneTolerance, R::kMaxPlaneTolerance, "%.4f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Relative inverse depth error. Lower values protect silhouettes. Higher values fill more gaps."));
                numeric_edit::SliderFloat(_SL("Normal threshold"), &rt.upsampleNormalThreshold,
                    R::kMinUpsampleNormal, R::kMaxUpsampleNormal, "%.2f", clamp);
                ImGui::SetItemTooltip("%s", _SL("Minimum normal dot product. Raise it to limit light leaking around corners."));
            }
        }
        ImGui::Checkbox(_SL("Sun shadows at hits"), &rt.sunShadows);
        ImGui::SetItemTooltip("%s", _SL("Check the main sun at indirect hits. Extra shadow rays are outside the GI ray count."));
        numeric_edit::SliderInt(_SL("Samples per pixel"), &rt.samples, 1, R::kMaxSamples, "%d", clamp);
        numeric_edit::SliderFloat(_SL("GI ray distance"), &rt.maxDistance, R::kMinDistance, R::kMaxDistance, "%.1f", clamp);
        numeric_edit::SliderFloat(_SL("Origin bias"), &rt.normalBias, R::kMinBias, R::kMaxBias, "%.3f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Move each ray origin along the normal in scene units to reduce self-intersections."));
        numeric_edit::SliderFloat(_SL("Radiance limit"), &rt.radianceClamp, R::kMinClamp, R::kMaxClamp, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", _SL("Lower limits suppress isolated bright samples and can dim small lights."));
        numeric_edit::SliderFloat(_SL("RTGI history"), &rt.historyWeight, 0.f, R::kMaxHistoryWeight, "%.2f", clamp);
        ImGui::SetItemTooltip("%s", rt.Guided()
            ? _SL("Base weight. Stable surfaces can use up to 0.036 more. Zero disables history and adaptive reuse.")
            : _SL("Higher weights smooth noise and delay the response to lighting changes."));
        if (rt.Restir()) DrawHybridBounce(rt);
        DrawRtgiCache(render, editor, cache);
        if (ImGui::Button(_SL("Reset RTGI tracing"))) {
            const bool fallback = rt.fallback;
            const auto technique = rt.technique;
            rt = R{};
            rt.enabled = true;
            rt.fallback = fallback;
            rt.technique = technique;
        }
        ImGui::Checkbox(_SL("Enable SSGI fallback"), &rt.fallback);
        ImGui::SetItemTooltip("%s", _SL("Use SSGI when RTGI is unavailable. DDGI keeps its own fallback switch."));
        if (rt.fallback) {
            int method = static_cast<int>(render.ssgi.method);
            if (ImGui::Combo(_SL("SSGI method"), &method, screenMethods, screenMethodCount))
                render.ssgi.method = static_cast<ScreenSpaceGiMethod>(method);
            DrawGiQuality(render);
        }
        ImGui::PopItemWidth();
    }

    static void DrawUnifiedGiSettings(RenderSettings& render, const RenderOverrides& overrides) {
        auto& lighting = render.giLighting;
        const bool ibl = overrides.IblEnabled(render);
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.52f);
        if (!render.rtgi.enabled) DrawGiQuality(render);
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        numeric_edit::SliderFloat(_SL("Bounce gain"), &lighting.intensity, 0.f, GiLightingSettings::kMaxIntensity, "%.2f", clamp);
        if (ImGui::BeginItemTooltip()) {
            const auto& screen = ResolveGiLighting(render).ssgi;
            ImGui::TextUnformatted(_SL("Scales local indirect light without changing direct light or exposure."));
            ImGui::Text(_SL("Gains before exposure   Bounce %.2f   Sky %.2f"),
                screen.intensity, ibl ? render.environment.intensity * screen.skyIntensity : 0.f);
            ImGui::EndTooltip();
        }
        ImGui::BeginDisabled(!ibl);
        numeric_edit::SliderFloat(_SL("Sky diffuse"), &lighting.skyIntensity, 0.f, GiLightingSettings::kMaxIntensity, "%.2f", clamp);
        ImGui::SetItemTooltip("%s\n%s", _SL("Sky diffuse replaces Diffuse strength in Environment / IBL."),
            _SL("Multiplies total IBL intensity once. Specular reflections keep their own strength."));
        ImGui::EndDisabled();
        if (!ibl) ImGui::TextWrapped("%s", _SL("IBL is off. Check Environment / IBL and the scene override."));
        if (render.ddgi.enabled && !render.rtgi.enabled) ImGui::Checkbox(_SL("Multiple diffuse bounces"), &lighting.multiBounce);
        const char* views[]{_SL("Off"), _SL("Indirect only"), _SL("Sky only"), _SL("Sky visibility"), _SL("Effective gains")};
        static_assert(IM_ARRAYSIZE(views) == static_cast<int>(GiDebugView::Gains) + 1);
        int view = static_cast<int>(lighting.debugView);
        if (ImGui::Combo(_SL("GI debug"), &view, views, IM_ARRAYSIZE(views)))
            lighting.debugView = static_cast<GiDebugView>(view);
        ImGui::SetItemTooltip("%s", _SL("This view is temporary and applies to all unified GI methods."));
        ImGui::PopItemWidth();
        if (lighting.debugView == GiDebugView::Gains)
            ImGui::TextWrapped("%s", _SL("Red = bounce, green = GI sky, blue = IBL fallback. Each gain x is shown as x / (1 + x)."));
        else if (lighting.debugView == GiDebugView::Visibility)
            ImGui::TextWrapped("%s", _SL("White shows visible sky. Black shows full occlusion."));
        if (render.rtgi.enabled) {
            if (ImGui::Button(_SL("Reset GI gains"))) {
                lighting.intensity = GiLightingSettings{}.intensity;
                lighting.skyIntensity = GiLightingSettings{}.skyIntensity;
            }
        } else if (ImGui::Button(_SL("Reset unified GI"))) {
            lighting = GiLightingSettings{};
            lighting.mode = GiLightingMode::Unified;
        }
    }

    static void DrawGlobalIllumination(RenderSettings& render, const RenderOverrides& overrides, EditorState& editor,
        const RenderCapabilities& capabilities, bool diagnosticsActive) {
        const bool available = render.path == RenderPath::Deferred && !diagnosticsActive;
        if (!available)
            ImGui::TextWrapped("%s", _SL("GI runs in the Deferred Default view."));

        auto& screen = render.ssgi;
        auto& probes = render.ddgi;
        auto& rt = render.rtgi;
        bool enabled = render.giEnabled && (screen.enabled || probes.enabled || rt.enabled);
        ImGui::BeginDisabled(!available);
        if (ImGui::Checkbox(_SL("Enable GI"), &enabled)) {
            render.giEnabled = enabled;
            if (enabled && !screen.enabled && !probes.enabled && !rt.enabled) screen.enabled = true;
        }

        constexpr int ddgiMethod = static_cast<int>(ScreenSpaceGiMethod::RadianceCascades) + 1;
        constexpr int rtgiMethod = ddgiMethod + 1;
        const char* methods[] = {_SL("Visibility slices"), _SL("Ray march"), _SL("Radiance Cascades (RC)"),
            _SL("DDGI"), _SL("Ray traced GI (RTGI)")};
        static_assert(IM_ARRAYSIZE(methods) == rtgiMethod + 1);
        const int selected = rt.enabled ? rtgiMethod : probes.enabled ? ddgiMethod : static_cast<int>(screen.method);
        ImGui::TextUnformatted(_SL("GI Method"));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##GiMethod", methods[selected])) {
            for (int method = 0; method < IM_ARRAYSIZE(methods); ++method) {
                if (ImGui::Selectable(methods[method], method == selected)) {
                    render.giEnabled = enabled;
                    probes.enabled = method == ddgiMethod;
                    rt.enabled = method == rtgiMethod;
                    if (method < ddgiMethod) {
                        screen.method = static_cast<ScreenSpaceGiMethod>(method);
                        screen.enabled = true;
                    }
                }
                if (method == selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        // RTGI always uses the unified response, including its SSGI fallback.
        // Keep the user's original calibration intact for the other methods.
        auto& lighting = render.giLighting;
        const char* modes[]{_SL("Legacy"), _SL("Unified")};
        int mode = static_cast<int>(rt.enabled ? GiLightingMode::Unified : lighting.mode);
        ImGui::BeginDisabled(rt.enabled);
        ImGui::SetNextItemWidth(RenderSettingWidth(_SL("GI calibration")));
        if (ImGui::Combo(_SL("GI calibration"), &mode, modes, IM_ARRAYSIZE(modes))) {
            lighting.mode = static_cast<GiLightingMode>(mode);
            lighting.debugView = GiDebugView::Off;
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", rt.enabled
                ? _SL("RTGI uses Unified gains. Enable the DDGI world cache for additional bounces.")
                : _SL("Unified shares gains and quality across methods. Legacy restores the original per-method settings."));
        const bool unified = rt.enabled || lighting.mode == GiLightingMode::Unified;
        if (enabled) {
            if (available && (rt.enabled || probes.enabled)) DrawRayGiStatus(render, editor, capabilities);
            if (unified) DrawUnifiedGiSettings(render, overrides);
            if (rt.enabled) {
                DrawRtgiSettings(render, editor, capabilities.rtgi.cache, methods, ddgiMethod);
            } else if (probes.enabled) {
                ImGui::SeparatorText(_SL("DDGI Settings"));
                if (!render.independentEmitters) {
                    DrawDdgiEmitterPolicy(probes);
                    if (probes.emitterPolicy != DdgiEmitterPolicy::Off) DrawEmitterSampling(render);
                }
                if (unified) {
                    DrawDdgiCharacterSwitches(probes);
                    if (ImGui::Button(_SL("Clear DDGI history"))) ++editor.ddgiResetSequence;
                } else {
                    DrawDdgiSettings(render, overrides, editor, capabilities);
                }
                if (available && capabilities.rayQueryEnabled && editor.rayQueryView == RayQueryView::Off)
                    DrawDdgiStatus(ResolveGiLighting(render).ddgi, capabilities.ddgi, render.independentEmitters);
                if (ImGui::TreeNode(_SL("Screen-space fallback"))) {
                    ImGui::Checkbox(_SL("Enable SSGI fallback"), &screen.enabled);
                    ImGui::SetItemTooltip("%s", _SL("Uses the selected screen-space method when DDGI cannot run."));
                    if (screen.enabled) {
                        int method = static_cast<int>(screen.method);
                        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
                        if (ImGui::Combo(_SL("SSGI method"), &method, methods, ddgiMethod))
                            screen.method = static_cast<ScreenSpaceGiMethod>(method);
                        if (!unified) DrawScreenSpaceGiSettings(render, overrides);
                    }
                    ImGui::TreePop();
                }
            } else if (!unified) {
                ImGui::SeparatorText(_SL("Screen-space GI Settings"));
                DrawScreenSpaceGiSettings(render, overrides);
            }
        }
        ImGui::EndDisabled();
    }

    static void DrawSunSettings(SunSettings& sun) {
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.46f);
        ImGui::Checkbox(_SL("Sun Disk"), &sun.diskEnabled);
        ImGui::SetItemTooltip("%s", _SL("Follows the primary directional light (MainSun) or the solar clock. Turn off if the sky image already contains the sun."));
        if (sun.diskEnabled) {
            numeric_edit::SliderFloat(_SL("Angular diameter"), &sun.diameterDegrees,
                SunSettings::kMinDiameter, SunSettings::kMaxDiameter, "%.2f deg", clamp);
            ImGui::SetItemTooltip("%s", _SL("Apparent width of the sun in degrees. The default is 0.53 degrees."));
            numeric_edit::SliderFloat(_SL("Disk brightness"), &sun.diskIntensity, 0.f, SunSettings::kMaxDisk, "%.2f", clamp);
            ImGui::SetItemTooltip(_SL("Scales the visible disk from 0 to %.0fx without changing scene lighting."), SunSettings::kMaxDisk);
            numeric_edit::SliderFloat(_SL("Halo strength"), &sun.haloIntensity, 0.f, SunSettings::kMaxHalo, "%.2f", clamp);
            ImGui::SetItemTooltip(_SL("Scales the glow around the sun from 0 to %.0fx."), SunSettings::kMaxHalo);
        }
        ImGui::Checkbox(_SL("Lens Flare"), &sun.lensFlareEnabled);
        ImGui::SetItemTooltip("%s", _SL("Works independently of the sun disk. Objects and clouds in the physical atmosphere can block the flare."));
        if (sun.lensFlareEnabled) {
            numeric_edit::SliderFloat(_SL("Flare strength"), &sun.flareIntensity, 0.f, SunSettings::kMaxFlare, "%.2f", clamp);
            ImGui::SetItemTooltip(_SL("Scales the entire flare from 0 to %.0fx, including ghosts and streaks."), SunSettings::kMaxFlare);
            numeric_edit::SliderFloat(_SL("Ghost strength"), &sun.ghostIntensity, 0.f, SunSettings::kMaxGhost, "%.2f", clamp);
            ImGui::SetItemTooltip("%s", _SL("Controls the colored lens reflections along the line through the sun and the screen center."));
            numeric_edit::SliderFloat(_SL("Streak strength"), &sun.streakIntensity, 0.f, SunSettings::kMaxStreak, "%.2f", clamp);
        }
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset sun disk and flare"))) sun = SunSettings{};
    }

    static void DrawEnvironmentLightingSettings(RenderSettings& render, const RenderOverrides& overrides,
        bool unifiedGiActive) {
        ImGui::Checkbox(_SL("Image-based Lighting (IBL)"), &render.iblEnabled);
        if (overrides.iblEnabled.has_value()) {
            ImGui::TextDisabled(_SL("Scene IBL override: %s"), *overrides.iblEnabled ? _SL("IBL On") : _SL("IBL Off"));
            ImGui::Checkbox(_SL("Ignore scene override (debug)"), &render.environment.ignoreSceneOverride);
        }
        PushRenderFieldWidth(_SL("Specular strength"));
        numeric_edit::SliderFloat(_SL("Total intensity"), &render.environment.intensity, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("Global intensity, tint and saturation affect both the sky and environment lighting."));
        numeric_edit::ColorEdit3(_SL("Environment tint"), render.environment.tint.data(), ImGuiColorEditFlags_Float);
        numeric_edit::SliderFloat(_SL("Saturation"), &render.environment.saturation, 0.0f, 2.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (!render.environment.atmosphere.enabled)
            numeric_edit::SliderFloat(_SL("Rotation (deg)"), &render.environment.rotationDegrees, -180.0f, 180.0f, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::BeginDisabled(!overrides.IblEnabled(render));
        ImGui::BeginDisabled(unifiedGiActive);
        numeric_edit::SliderFloat(_SL("Diffuse strength"), &render.environment.diffuseIntensity, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("Scales diffuse sky lighting for legacy IBL, SSGI and DDGI."));
        ImGui::EndDisabled();
        if (unifiedGiActive) ImGui::TextWrapped("%s", _SL("Use Sky diffuse in Global Illumination."));
        numeric_edit::SliderFloat(_SL("Specular strength"), &render.environment.specularIntensity, 0.0f, 4.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("Scales environment reflections in all sky lighting modes."));
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset environment"))) {
            render.environment = EnvironmentLightingSettings{};
            render.iblEnabled = true;
        }
        ImGui::SetItemTooltip("%s", _SL("Resets IBL, sky, atmosphere and sun settings."));
    }

    static std::optional<GameResolution> s_CustomGameSize;

    static void DrawGameWindowSettings(RenderSystem& renderer, EditorState& editor) {
        const bool embedded = renderer.UsesEmbeddedGameWindow();
        const auto applied = renderer.GetDisplaySettings();
        const bool automatic = embedded && editor.gameResolution.IsAutomatic();
        const GameResolution appliedSize{applied.width, applied.height};
        if (!s_CustomGameSize)
            s_CustomGameSize = !automatic && appliedSize.IsValid() && !appliedSize.IsAutomatic()
                ? appliedSize : GameResolution{1920, 1080};
        auto& custom = *s_CustomGameSize;
        const auto applySize = [&](GameResolution size) {
            if (renderer.ApplyDisplaySettings({size.width, size.height, applied.fullscreen}))
                custom = size;
            else
                EngineUi::ShowToast(_SL("Could not apply game resolution"));
        };

        const std::string current = automatic ? _SL("Auto (fit Game panel)")
            : std::format("{} x {}", applied.width, applied.height);
        ImGui::TextUnformatted(_SL("Game resolution"));
        ImGui::SameLine();
        ImGui::TextDisabled("%s", _SL("Session only"));
        if (embedded) ImGui::SetItemTooltip("%s", _SL("Fixed resolution keeps its aspect ratio inside Game. Auto follows the panel size."));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("###GameResolution", current.c_str())) {
            if (embedded) {
                if (ImGui::Selectable(_SL("Auto (fit Game panel)"), automatic)) editor.gameResolution = {};
                if (automatic) ImGui::SetItemDefaultFocus();
            }
            for (const auto resolution : kGameResolutions) {
                const std::string label = std::format("{} x {}", resolution.width, resolution.height);
                const bool selected = !automatic && resolution == appliedSize;
                if (ImGui::Selectable(label.c_str(), selected)) applySize(resolution);
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
        if (automatic && editor.isGameViewportVisible)
            ImGui::TextDisabled(_SL("Game panel size: %d x %d px"), applied.width, applied.height);

        const numeric_edit::DomainScope domain(numeric_edit::Domain::Workspace);
        ImGui::TextUnformatted(_SL("Custom game size"));
        const float fieldWidth = std::max(1.0f, (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        const float secondColumn = ImGui::GetCursorPosX() + fieldWidth + ImGui::GetStyle().ItemSpacing.x;
        ImGui::BeginGroup();
        ImGui::TextUnformatted(_SL("Width (px)"));
        ImGui::SetNextItemWidth(fieldWidth);
        numeric_edit::InputInt("###GameResolutionWidth", &custom.width, 0);
        ImGui::EndGroup();
        ImGui::SameLine(secondColumn);
        ImGui::BeginGroup();
        ImGui::TextUnformatted(_SL("Height (px)"));
        ImGui::SetNextItemWidth(fieldWidth);
        numeric_edit::InputInt("###GameResolutionHeight", &custom.height, 0);
        ImGui::EndGroup();
        const bool valid = custom.IsValid() && !custom.IsAutomatic();
        ImGui::BeginDisabled(!valid || (!automatic && custom == appliedSize));
        const auto applyLabel = std::format("{}###ApplyGameResolution", _SL("Apply game size"));
        if (ImGui::Button(applyLabel.c_str())) applySize(custom);
        ImGui::EndDisabled();
        if (!valid)
            ImGui::TextWrapped("%s", _SL("Supported size: 640-7680 x 360-4320"));
    }

    enum class RenderPage { Output, Geometry, Lighting, Gi, Post, Rays };

    struct RenderPageInfo {
        RenderPage kind;
        const char* title;
        const char* id;
        const char* hint;
    };

    static fs::path ChooseReferenceFile() {
        const auto suggested = "PT-" + std::to_string(std::time(nullptr)) + ".exr";
#if defined(_WIN32)
        wchar_t filename[32768]{};
        std::copy(suggested.begin(), suggested.end(), filename);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = GetActiveWindow();
        dialog.lpstrTitle = L"Save linear path tracing reference";
        dialog.lpstrFilter = L"OpenEXR RGB float32\0*.exr\0\0";
        dialog.lpstrDefExt = L"exr";
        dialog.lpstrFile = filename;
        dialog.nMaxFile = DWORD(std::size(filename));
        dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
        if (GetSaveFileNameW(&dialog)) return fs::path(filename);
        if (const auto error = CommDlgExtendedError())
            EngineUi::LogPrintf("Could not open the EXR dialog (%lu)\n", error);
        return {};
#else
        return fs::path(suggested);
#endif
    }

    static void DrawPathTracingSettings(PathTracingSettings& pt, const PathTracingStatus& status, RenderSystem* renderer) {
        if (!status.message.empty()) ImGui::TextWrapped("%s", _SL(status.message.c_str()));
        else if (!status.active) ImGui::TextWrapped("%s", _SL("Path tracing is inactive."));
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48f);
        const char* modes[] = {_SL("Reference PT"), _SL("Scene Match PT")};
        int mode = static_cast<int>(pt.mode);
        if (ImGui::Combo(_SL("Path tracing mode"), &mode, modes, IM_ARRAYSIZE(modes)))
            pt.mode = static_cast<PathTracingMode>(mode);
        ImGui::SetItemTooltip("%s", _SL("Scene Match PT uses scene lighting gains and volumetric lighting. EXR is saved before post-processing."));
        constexpr auto clamp = ImGuiSliderFlags_AlwaysClamp;
        numeric_edit::SliderInt(_SL("Max bounces"), &pt.maxBounces, 0, PathTracingSettings::kMaxBounces, "%d", clamp);
        ImGui::SetItemTooltip("%s", _SL("Bounces after the first visible surface."));
        numeric_edit::SliderInt(_SL("Samples per frame"), &pt.samplesPerFrame, 1, PathTracingSettings::kMaxSamplesPerFrame, "%d", clamp);
        numeric_edit::SliderInt(_SL("Target samples"), &pt.targetSamples, 1, PathTracingSettings::kMaxTargetSamples, "%d", clamp);
        const char* views[] = {_SL("Final"), _SL("Direct lighting"), _SL("Indirect diffuse"),
            _SL("Indirect specular"), _SL("Emission and background")};
        ImGui::Combo(_SL("Path tracing view"), &pt.debugView, views, IM_ARRAYSIZE(views));
        ImGui::PopItemWidth();
        const auto target = uint32_t(std::max(pt.targetSamples, 1));
        const bool done = status.active && status.samples >= target;
        const auto label = std::format("{} / {} SPP", status.samples, target);
        ImGui::ProgressBar(std::min(1.f, float(status.samples) / target), ImVec2(-1.f, 0.f), label.c_str());
        if (status.active) {
            ImGui::Text("%u x %u   %s", status.width, status.height,
                done ? _SL("Sample target reached") : _SL("Accumulating"));
            if (!done && status.samples <= uint32_t(pt.samplesPerFrame))
                ImGui::TextWrapped("%s", _SL("Keep the camera, lighting and scene still to accumulate samples."));
        }
        const auto preset = [&](const char* label, PathTracingMode presetMode) {
            if (ImGui::Button(label)) {
                pt.mode = presetMode;
                pt.maxBounces = 4;
                pt.targetSamples = 1024;
                pt.debugView = 0;
            }
            ImGui::SetItemTooltip("%s", _SL("Uses the final view. Increasing the target keeps compatible samples."));
        };
        preset(_SL("Reference (4 bounces, 1024 SPP)"), PathTracingMode::Reference);
        preset(_SL("Scene Match (4 bounces, 1024 SPP)"), PathTracingMode::SceneMatch);
        if (ImGui::Button(_SL("Reset accumulation"))) ++pt.resetSequence;
        ImGui::BeginDisabled(!renderer || !status.active);
        if (status.exportPending) {
            if (ImGui::Button(_SL("Cancel EXR export"))) renderer->CancelPathTracingReference();
        } else {
            if (ImGui::Button(done ? _SL("Save EXR") : _SL("Save EXR at target"))) {
                const auto path = ChooseReferenceFile();
                if (!path.empty()) renderer->RequestPathTracingReference(path);
            }
            ImGui::SetItemTooltip("%s", _SL("Save this view as linear RGB32F before exposure, bloom and tone mapping. Choose a new filename."));
        }
        ImGui::EndDisabled();
        if (!status.exportMessage.empty()) ImGui::TextWrapped("%s", _SL(status.exportMessage.c_str()));
        if (!status.exportPath.empty()) {
            ImGui::TextWrapped("%s", status.exportPath.c_str());
            if (ImGui::Button(_SL("Copy EXR path"))) ImGui::SetClipboardText(status.exportPath.c_str());
        }
    }

    static const RenderPageInfo& DrawRenderNavigation(RenderSettings& render, EditorState& editor,
        const RenderCapabilities& capabilities, RenderSystem* renderer) {
        ImGui::SetNextItemWidth(RenderSettingWidth(_SL("Renderer")));
        if (ImGui::BeginCombo(_SL("Renderer"), RenderPathLabel(render.path))) {
            for (const auto path : {RenderPath::Forward, RenderPath::Deferred, RenderPath::PathTracing}) {
                if (ImGui::Selectable(RenderPathLabel(path), render.path == path)) SelectRenderPath(render, editor, path);
            }
            ImGui::EndCombo();
        }
        ImGui::SetItemTooltip("%s", _SL("Render settings are included when saving the scene. Stop Play before saving."));
        if (render.path == RenderPath::PathTracing) DrawPathTracingSettings(render.pathTracing, capabilities.pathTracing, renderer);

        static constexpr RenderPageInfo pages[] = {
            {RenderPage::Output, "Output", "RenderOutput", "Resolution, VSync, upscaling and anti-aliasing"},
            {RenderPage::Geometry, "Geometry", "RenderGeometry", "Culling, instancing, LOD and particles"},
            {RenderPage::Lighting, "Lighting", "RenderLighting", "Shadows, reflections, occlusion and volumetric lighting"},
            {RenderPage::Gi, "GI & Sky", "RenderGi", "Global illumination, IBL, atmosphere and sun"},
            {RenderPage::Post, "Post FX", "RenderPost", "Exposure, tone mapping, bloom and mosaic"},
            {RenderPage::Rays, "Ray Query", "RenderRays", "Shared ray tracing resources and diagnostics"},
        };
        const auto key = ImGui::GetID("##RenderPage");
        auto* storage = ImGui::GetStateStorage();
        int selected = std::clamp(storage->GetInt(key), 0, IM_ARRAYSIZE(pages) - 1);
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float width = ImGui::GetContentRegionAvail().x;
        float minWidth = 0.f;
        for (const auto& page : pages)
            minWidth = std::max(minWidth, ImGui::CalcTextSize(_SL(page.title)).x + 2.f * ImGui::GetStyle().FramePadding.x);
        const int columns = width >= 6 * minWidth + 5 * gap ? 6 : width >= 3 * minWidth + 2 * gap ? 3 : 2;
        const float cell = std::max(1.f, std::floor((width - (columns - 1) * gap) / columns));
        for (int i = 0; i < IM_ARRAYSIZE(pages); ++i) {
            const auto& page = pages[i];
            if (i % columns) ImGui::SameLine();
            const bool active = selected == i;
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, editor_theme::Color(editor_theme::kAccent));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, editor_theme::Color(editor_theme::kAccent));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, editor_theme::Color(editor_theme::kBorder));
                ImGui::PushStyleColor(ImGuiCol_Text, editor_theme::Color(editor_theme::kPaper));
            }
            if (ImGui::Button(PanelTitle(page.title, page.id).c_str(), {cell, 0.f})) {
                selected = i;
                storage->SetInt(key, selected);
            }
            if (active) ImGui::PopStyleColor(4);
            ImGui::SetItemTooltip("%s", _SL(page.hint));
        }
        return pages[selected];
    }

    // Each page scrolls independently. Use untranslated storage keys for the section states.
    static bool RenderSection(const char* label, bool open = true) {
        ImGui::SetNextItemStorageID(ImGui::GetID(label));
        return ImGui::CollapsingHeader(_SL(label), open ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_None);
    }

    struct RenderViewState {
        int mode;
        bool reflectionDebug = false;
        bool unifiedGi = false;
        bool indirectOnly = false;
        bool unitlessGi = false;
    };

    static RenderViewState GetRenderViewState(const RenderSettings& render, const EditorState& editor,
        const RenderCapabilities& capabilities) {
        const int mode = editor_viewport::ActiveRenderMode(editor, editor_viewport::RenderGameViewport(editor));
        if (mode != view_mode::Default) return {mode};

        // A selected ray backend can still fall back to screen space. Use its last reported status.
        const bool rayLighting = editor.rayQueryView == RayQueryView::Off;
        const bool ddgi = rayLighting && UsesDdgi(render) && capabilities.ddgi.active;
        const bool rtgi = rayLighting && UsesRtgi(render) && capabilities.rtgi.active;
        const bool screen = !ddgi && !rtgi && (!UsesRtgi(render) || rayLighting) && UsesScreenSpaceGi(render);
        const bool reflectionDebug = rayLighting && render.path == RenderPath::Deferred && render.ssrEnabled &&
            render.reflections.mode != ReflectionMode::Ssr && capabilities.reflections.active &&
            render.reflections.debug != ReflectionDebug::Off;
        const auto gi = ResolveGiLighting(render);
        if (rtgi && render.rtgi.BounceInspecting())
            return {mode, reflectionDebug, true, true, render.rtgi.bounceView >= RtgiBounceView::Budget};
        if (rtgi && capabilities.rtgi.cache.active && render.rtgi.cacheOnly && !render.rtgi.Hybrid())
            return {mode, reflectionDebug, true, true, false};
        if (rtgi && render.rtgi.Inspecting())
            return {mode, reflectionDebug, true, true, render.rtgi.UnitlessView()};
        const auto giView = ddgi ? gi.ddgi.DebugView() : (rtgi || screen) ? gi.ssgi.DebugView() : 0u;
        const bool indirectOnly = reflectionDebug || (ddgi ? giView != 0 : (rtgi || screen) && gi.ssgi.DebugOnly());
        return {mode, reflectionDebug, (ddgi || rtgi || screen) && gi.ssgi.unifiedLighting, indirectOnly, giView >= 3u};
    }

    static void DrawOutputSettings(RenderSettings& render, EditorState& editor, RenderSystem* renderSys,
        const RenderCapabilities& capabilities, const RenderViewState& view) {
        if (renderSys && RenderSection("Game window")) DrawGameWindowSettings(*renderSys, editor);

        if (RenderSection("Presentation")) {
            ImGui::Checkbox(_SL("VSync"), &render.vsyncEnabled);
            ImGui::SetItemTooltip("%s", _SL("The driver may limit frame rate even with VSync off. See Diagnostics for the actual mode."));
        }
        if (!RenderSection("Anti-aliasing")) return;
        ImGui::BeginDisabled(view.mode != view_mode::Default);
        ImGui::TextUnformatted(_SL("Super Resolution"));
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##SuperResolution", _SL(SuperResolutionLabel(render.superResolution)))) {
            for (const auto mode : {SuperResolution::Off, SuperResolution::DlssQuality, SuperResolution::Dlaa}) {
                ImGui::BeginDisabled(mode != SuperResolution::Off && !capabilities.dlssAvailable);
                if (ImGui::Selectable(_SL(SuperResolutionLabel(mode)), render.superResolution == mode))
                    render.superResolution = mode;
                ImGui::EndDisabled();
            }
            ImGui::EndCombo();
        }
        if (!capabilities.dlssAvailable || render.superResolution != SuperResolution::Off) {
            if (capabilities.dlssAvailable && (render.path != RenderPath::Deferred || !editor.lastRenderedGameViewport))
                ImGui::TextWrapped(_SL("%s applies to the Deferred Game Viewport."), _SL(SuperResolutionLabel(render.superResolution)));
            else ImGui::TextWrapped("%s", _SL(capabilities.dlssStatus));
        }
        if (render.path == RenderPath::Forward) {
            const std::string msaaLabel = render.msaaSamples > 1 ? std::to_string(render.msaaSamples) + "x" : _SL("Off");
            if (ImGui::BeginCombo("MSAA", msaaLabel.c_str())) {
                for (uint32_t count : {1u, 2u, 4u, 8u}) {
                    const bool supported = (capabilities.msaaSampleCounts & count) != 0;
                    ImGui::BeginDisabled(!supported);
                    const std::string label = count == 1 ? _SL("Off") : std::to_string(count) + "x";
                    if (ImGui::Selectable(label.c_str(), render.msaaSamples == count)) render.msaaSamples = count;
                    ImGui::EndDisabled();
                }
                ImGui::EndCombo();
            }
            if ((capabilities.msaaSampleCounts & render.msaaSamples) == 0)
                ImGui::TextWrapped(_SL("Requested MSAA unavailable. Using %ux."), capabilities.activeMsaaSamples);
        } else {
            ImGui::TextDisabled("%s", _SL("MSAA 1x in Deferred"));
            ImGui::SetItemTooltip("%s", _SL("Forward MSAA preference is retained when switching paths."));
        }
        ImGui::BeginDisabled(capabilities.dlssActive || view.reflectionDebug);
        ImGui::Checkbox(_SL("Temporal Anti-aliasing (TAA)"), &render.taaEnabled);
        ImGui::BeginDisabled(!render.taaEnabled);
        ImGui::SetNextItemWidth(RenderSettingWidth(_SL("TAA history weight")));
        numeric_edit::SliderFloat(_SL("TAA history weight"), &render.taaHistoryWeight, 0.05f, 0.98f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", _SL("Higher values smooth more but respond more slowly to changes. MSAA and TAA can be combined."));
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (capabilities.dlssActive) ImGui::TextWrapped("%s", _SL("Super Resolution replaces TAA."));
        else if (view.reflectionDebug) ImGui::TextWrapped("%s", _SL("Reflection diagnostics pause TAA."));
        ImGui::EndDisabled();
    }

    static void DrawGeometrySettings(RenderSettings& render, bool sceneScannerAvailable, const RenderViewState& view) {
        PushRenderFieldWidth(_SL("Meshlet pixel error"));
        if (RenderSection("Visibility & instancing")) {
            ImGui::Checkbox(_SL("Frustum Culling"), &render.frustumCullingEnabled);
            ImGui::BeginDisabled(!render.frustumCullingEnabled);
            numeric_edit::SliderFloat(_SL("Frustum Padding"), &render.frustumCullingPadding, 0.0f, 10.0f, "%.2f",
                ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            ImGui::Checkbox(_SL("GPU Instancing + Indirect Draw"), &render.gpuInstancingEnabled);
            ImGui::SetItemTooltip("%s", _SL("Groups rigid meshes by material. Disable to preserve the original draw order for overlapping surfaces."));
        }
        if (RenderSection("GPU culling & meshlets")) {
            const bool canCull = render.path == RenderPath::Deferred && view.mode == view_mode::Default &&
                render.frustumCullingEnabled && render.gpuInstancingEnabled;
            if (!canCull)
                ImGui::TextWrapped("%s", _SL("Requires Deferred, Default shading, frustum culling and GPU instancing."));
            ImGui::BeginDisabled(!canCull);
            ImGui::Checkbox(_SL("GPU static culling + Hi-Z"), &render.gpuDrivenEnabled);
            ImGui::SetItemTooltip("%s", _SL("Uses current-frame depth to cull large static scenes."));
            ImGui::BeginDisabled(!render.gpuDrivenEnabled);
            ImGui::Checkbox(_SL("Hierarchical meshlet LOD"), &render.clusterLodEnabled);
            ImGui::BeginDisabled(!render.clusterLodEnabled);
            numeric_edit::SliderFloat(_SL("Meshlet pixel error"), &render.clusterLodPixelError, 0.25f, 4.0f, "%.2f px", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
            ImGui::Checkbox(_SL("Stream meshlet LOD pages"), &render.clusterStreamingEnabled);
            ImGui::SetItemTooltip("%s", _SL("Loads visible LOD index pages on demand. Missing pages draw finer geometry. Changes rebuild static buffers."));
            ImGui::BeginDisabled(!render.clusterStreamingEnabled);
            static constexpr uint32_t budgets[] = {1, 4, 8, 16, 24, 32, 40, 48, 64, 96};
            const std::string budget = std::to_string(render.clusterStreamBudgetMiB) + " MiB";
            if (ImGui::BeginCombo(_SL("LOD page pool"), budget.c_str())) {
                for (uint32_t value : budgets)
                    if (ImGui::Selectable((std::to_string(value) + " MiB").c_str(), value == render.clusterStreamBudgetMiB))
                        render.clusterStreamBudgetMiB = value;
                ImGui::EndCombo();
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }
        if (RenderSection("Spatial HLOD")) {
            ImGui::Checkbox(_SL("Enable HLOD"), &render.hlodEnabled);
            ImGui::SetItemTooltip("%s", _SL("Substitute distant cells of large static models. Disable to draw the original geometry."));
            ImGui::BeginDisabled(!render.hlodEnabled);
            numeric_edit::SliderFloat(_SL("HLOD pixel error"), &render.hlodPixelError, 0.5f, 6.0f, "%.1f px", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("%s", _SL("Estimated screen-space error. Higher values use simplified geometry closer to the camera."));
            ImGui::EndDisabled();
        }
        ImGui::PopItemWidth();
        ImGui::Separator();
        ImGui::Checkbox(_SL("Particle System"), &render.particlesEnabled);
        if (sceneScannerAvailable && RenderSection("Scene Scanner")) {
            const auto* saved = scene_numeric_baseline::Render();
            auto& scanner = render.sceneScanner;
            ImGui::PushItemWidth(std::min(RenderSettingWidth(_SL("Right-click samples")), RenderSettingWidth(_SL("Min. point radius"))));
            int sampleCount = scanner.gaussianSampleCount;
            const numeric_edit::BaselineScope sampleBaseline(sampleCount, saved ? &saved->sceneScanner.gaussianSampleCount : nullptr);
            if (numeric_edit::InputInt(_SL("Right-click samples"), &sampleCount, 0))
                scanner.gaussianSampleCount = std::clamp(sampleCount, SceneScannerSettings::MinGaussianSampleCount,
                    SceneScannerSettings::MaxGaussianSampleCount);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip(_SL("Samples per right-click scan (%d–%d). Only hits produce points."),
                    SceneScannerSettings::MinGaussianSampleCount, SceneScannerSettings::MaxGaussianSampleCount);
            const char* scanTemplates[]{_SL("Horizontal rows"), _SL("Vertical columns"), _SL("Staggered"), _SL("Spiral")};
            static_assert(IM_ARRAYSIZE(scanTemplates) == static_cast<int>(GaussianScanTemplate::Spiral) + 1);
            int scanTemplate = static_cast<int>(scanner.gaussianScanTemplate);
            ImGui::TextUnformatted(_SL("Gaussian scan template"));
            ImGui::SetNextItemWidth(-1.f);
            if (ImGui::Combo("##GaussianScanTemplate", &scanTemplate, scanTemplates, IM_ARRAYSIZE(scanTemplates)))
                scanner.gaussianScanTemplate = static_cast<GaussianScanTemplate>(scanTemplate);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Applies to the next right-click scan."));
            numeric_edit::SliderFloat(_SL("Center density"), &scanner.gaussianCenterDensity,
                SceneScannerSettings::MinGaussianCenterDensity, SceneScannerSettings::MaxGaussianCenterDensity,
                "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("0 gives uniform density. Higher values concentrate samples at the center.\n"
                    "Applies to the next right-click scan with any template."));
            numeric_edit::SliderFloat(_SL("Min. point radius"), &scanner.restrictedMinRadiusPixels,
                SceneScannerSettings::MinRestrictedMinRadiusPixels, SceneScannerSettings::MaxRestrictedMinRadiusPixels,
                "%.2f px", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Sets the minimum screen radius of existing points, including the short axis of surface splats."));
            ImGui::PopItemWidth();
            if (ImGui::Button(_SL("Reset scanner settings"))) scanner = SceneScannerSettings{};
        }
    }

    static void DrawAmbientOcclusionSettings(RenderSettings& render, int mode) {
        ImGui::BeginDisabled(mode != view_mode::Default);
        ImGui::Checkbox(_SL("Ambient Occlusion (AO)"), &render.ssaoEnabled);
        ImGui::EndDisabled();
        ImGui::BeginDisabled(mode != view_mode::SSAO && (mode != view_mode::Default || !render.ssaoEnabled));
        int aoMode = static_cast<int>(render.ambientOcclusionMode);
        const char* aoModes[] = {"SSAO", "GTAO"};
        static_assert(IM_ARRAYSIZE(aoModes) == static_cast<int>(AmbientOcclusionMode::Gtao) + 1);
        if (ImGui::Combo(_SL("AO method"), &aoMode, aoModes, IM_ARRAYSIZE(aoModes)))
            render.ambientOcclusionMode = static_cast<AmbientOcclusionMode>(aoMode);
        ImGui::Checkbox(_SL("Half-resolution AO"), &render.ssaoHalfResolution);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", _SL("Computes occlusion at half width and height, then uses scene depth and normals to preserve edges."));
        const auto drawAoSliders = [](auto& settings) {
            numeric_edit::SliderFloat(_SL("AO radius"), &settings.radius, RenderSettings::kMinAoRadius,
                RenderSettings::kMaxAoRadius, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Search radius in scene units."));
            numeric_edit::SliderFloat(_SL("AO strength"), &settings.strength, 0.0f,
                RenderSettings::kMaxAoStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("0 gives no occlusion. 1 uses the computed result. Higher values deepen occlusion."));
            numeric_edit::SliderFloat(_SL("AO bias"), &settings.bias, 0.0f,
                RenderSettings::kMaxAoBias, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Offset in scene units. Higher values reduce self-occlusion and can soften fine contact shadows."));
        };
        if (render.ambientOcclusionMode == AmbientOcclusionMode::Gtao) {
            drawAoSliders(render.gtao);
            numeric_edit::SliderFloat(_SL("GTAO thickness"), &render.gtao.thickness, 0.0f,
                GtaoSettings::kMaxThickness, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Fraction of the scene-space radius where depth falloff begins. Higher values retain more occlusion across depth gaps."));
            numeric_edit::SliderFloat(_SL("Max. radius (px)"), &render.gtao.maxRadiusPixels, GtaoSettings::kMinRadiusPixels,
                GtaoSettings::kMaxRadiusPixels, "%.0f px", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Maximum projected search radius in scene render pixels, including in half-resolution AO mode."));
            if (ImGui::Button(_SL("Reset GTAO"))) render.gtao = GtaoSettings{};
        } else {
            drawAoSliders(render.ssao);
            numeric_edit::SliderFloat(_SL("SSAO power"), &render.ssao.power, SsaoSettings::kMinPower,
                SsaoSettings::kMaxPower, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", _SL("Higher exponents darken the same amount of sampled occlusion."));
            if (ImGui::Button(_SL("Reset SSAO"))) render.ssao = SsaoSettings{};
        }
        ImGui::EndDisabled();
    }

    static void DrawVolumetricSettings(RenderSettings& render, const RenderViewState& view) {
        auto& fog = render.volumetricLighting;
        const bool matchBeauty = render.path == RenderPath::PathTracing &&
            render.pathTracing.mode == PathTracingMode::SceneMatch && render.pathTracing.debugView == 0;
        const bool fogAvailable = view.mode == view_mode::Default &&
            (render.path == RenderPath::Deferred || matchBeauty) && !view.indirectOnly;
        if (!fogAvailable)
            ImGui::TextWrapped("%s", _SL("Requires Deferred or Scene Match PT with Default shading and diagnostics off."));
        ImGui::BeginDisabled(!fogAvailable);
        ImGui::Checkbox(_SL("Volumetric Lighting"), &fog.enabled);
        ImGui::SetItemTooltip("%s", _SL("Scatters the primary directional light and spotlights through fog in the main view."));
        if (fog.enabled) {
            PushRenderFieldWidth(_SL("Fog anisotropy (g)"));
            numeric_edit::SliderFloat(_SL("Fog density"), &fog.density, 0.0f,
                VolumetricLightingSettings::kMaxDensity, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Extinction per scene unit. Higher values produce denser fog."));
            numeric_edit::SliderFloat(_SL("Fog scattering"), &fog.scatteringStrength, 0.0f,
                VolumetricLightingSettings::kMaxScatteringStrength, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Scales the light scattered by the fog."));
            numeric_edit::SliderFloat(_SL("Fog anisotropy (g)"), &fog.anisotropy,
                VolumetricLightingSettings::kMinAnisotropy, VolumetricLightingSettings::kMaxAnisotropy,
                "%+.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Positive values strengthen the glow when looking toward the light. Zero scatters uniformly."));
            numeric_edit::SliderFloat(_SL("Fog distance"), &fog.maxDistance,
                VolumetricLightingSettings::kMinDistance, VolumetricLightingSettings::kMaxDistance,
                "%.1f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Maximum sampling distance from the camera in scene units."));
            numeric_edit::SliderInt(_SL("Fog ray steps"), &fog.stepCount, VolumetricLightingSettings::kMinSteps,
                VolumetricLightingSettings::kMaxSteps, "%d", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Higher step counts improve beam detail and increase GPU cost."));
            ImGui::PopItemWidth();
            if (ImGui::Button(_SL("Reset Volumetric Lighting"))) fog = VolumetricLightingSettings{};
        }
        ImGui::EndDisabled();
    }

    static void DrawLightingSettings(RenderSettings& render, EditorState& editor,
        const RenderCapabilities& capabilities, const RenderViewState& view) {
        if (RenderSection("Shadows")) {
            DrawShadowMapResolution(render.shadowMapResolution);
            DrawContactShadowSettings(render, editor, capabilities);
        }
        if (RenderSection("Reflections")) {
            ImGui::BeginDisabled(view.mode != view_mode::Default);
            DrawReflectionSettings(render, editor, capabilities);
            ImGui::EndDisabled();
        }
        if (RenderSection("Ambient occlusion")) DrawAmbientOcclusionSettings(render, view.mode);
        if (RenderSection("Volumetrics")) DrawVolumetricSettings(render, view);
    }

    static void DrawGiAndSkySettings(RenderSettings& render, const RenderOverrides& overrides, EditorState& editor,
        const RenderCapabilities& capabilities, const RenderViewState& view) {
        if (RenderSection("Direct emitter lighting"))
            DrawDirectEmitters(render, capabilities, view.mode == view_mode::Default);
        if (RenderSection("Global Illumination"))
            DrawGlobalIllumination(render, overrides, editor, capabilities, view.mode != view_mode::Default);
        if (RenderSection("Environment / IBL", false))
            DrawEnvironmentLightingSettings(render, overrides, view.unifiedGi);
        if (RenderSection("Sky & atmosphere", false))
            DrawSkyboxSettings(render.environment, editor, capabilities.skybox);
        if (RenderSection("Sun disk & lens flare", false))
            DrawSunSettings(render.environment.sun);
    }

    static void DrawBloomSettings(RenderSettings& render) {
        ImGui::Checkbox(_SL("Enable Bloom"), &render.bloomEnabled);
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        ImGui::BeginDisabled(!render.bloomEnabled);
        numeric_edit::SliderFloat(_SL("Bloom Strength"), &render.bloomStrength, 0.0f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Controls how much of the blurred glow is added to the scene."));
        numeric_edit::SliderFloat(_SL("Bloom Threshold"), &render.bloom.threshold, 0.0f, 8.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Raise the scene-linear threshold to reserve glow for brighter highlights."));
        numeric_edit::SliderFloat(_SL("Bloom Soft Knee"), &render.bloom.softKnee, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Higher values make the glow fade in more gradually around the threshold."));
        numeric_edit::SliderFloat(_SL("Bloom Spread"), &render.bloom.spread, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Higher values give more weight to wider halos."));
        numeric_edit::SliderFloat(_SL("Bloom HDR Clamp"), &render.bloom.clamp, 0.1f, 32.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Caps bloom radiance before blur to reduce flashes from tiny highlights."));
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset Bloom"))) {
            const RenderSettings defaults;
            render.bloom = defaults.bloom;
            render.bloomEnabled = defaults.bloomEnabled;
            render.bloomStrength = defaults.bloomStrength;
        }
    }

    static void DrawToneMappingSettings(RenderSettings& render) {
        ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        numeric_edit::SliderFloat(_SL("Exposure"), &render.bloomExposure, 0.01f, 8.0f, "%.2f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Sets manual exposure and the fallback before a valid reading. Automatic exposure limits are relative to this value."));
        ImGui::Checkbox(_SL("Enable ACES"), &render.toneMapping.acesEnabled);
        if (!render.toneMapping.acesEnabled)
            ImGui::TextWrapped("%s", _SL("Without tone mapping, HDR values above display white are clipped."));
        ImGui::BeginDisabled(!render.toneMapping.acesEnabled);
        if (ImGui::TreeNode(_SL("ACES curve coefficients"))) {
            ImGui::TextWrapped("%s", _SL("Curve: x*(A*x+B)/(x*(C*x+D)+E)"));
            auto& curve = render.toneMapping.acesCurve;
            numeric_edit::SliderFloat("A", &curve[0], 0.0f, 5.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            numeric_edit::SliderFloat("B", &curve[1], 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            numeric_edit::SliderFloat("C", &curve[2], 0.0f, 5.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            numeric_edit::SliderFloat("D", &curve[3], 0.0f, 2.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            numeric_edit::SliderFloat("E", &curve[4], 0.001f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TreePop();
        }
        ImGui::EndDisabled();
        ImGui::PopItemWidth();
        if (ImGui::Button(_SL("Reset tone mapping"))) {
            render.toneMapping = ToneMappingSettings{};
            render.bloomExposure = RenderSettings{}.bloomExposure;
        }
    }

    static void DrawEyeAdaptationSettings(RenderSettings& render, const EyeAdaptationStatus& eyeStatus) {
        auto& eye = render.eyeAdaptation;
        ImGui::Checkbox(_SL("Enable Eye Adaptation"), &eye.enabled);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Automatic exposure targets middle gray at 0.18 before tone mapping."));
        if (eye.enabled) {
            if (eyeStatus.hasMeasurement) {
                ImGui::TextWrapped(_SL("Gain %.3gx  Target %.3gx  Metered luminance %.4g"),
                    eyeStatus.exposure, eyeStatus.targetExposure, eyeStatus.sceneLuminance);
            } else {
                ImGui::TextDisabled("%s", _SL("Awaiting scene measurement"));
            }
        }
        if (ImGui::TreeNode(_SL("Eye Adaptation settings"))) {
            PushRenderFieldWidth(_SL("Brightening rate"));
            ImGui::BeginDisabled(!eye.enabled);
            if (numeric_edit::SliderFloat(_SL("Min. change (EV)"), &eye.minEv, -12.0f, 12.0f, "%+.2f", ImGuiSliderFlags_AlwaysClamp))
                eye.maxEv = std::max(eye.minEv, eye.maxEv);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Lower limit on exposure adjustment relative to the reference exposure."));
            if (numeric_edit::SliderFloat(_SL("Max. change (EV)"), &eye.maxEv, -12.0f, 12.0f, "%+.2f", ImGuiSliderFlags_AlwaysClamp))
                eye.minEv = std::min(eye.minEv, eye.maxEv);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Upper limit on exposure adjustment relative to the reference exposure."));
            numeric_edit::SliderFloat(_SL("EV compensation"), &eye.compensation, -6.0f, 6.0f, "%+.2f", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Positive values bias automatic exposure brighter by the selected number of stops."));
            numeric_edit::SliderFloat(_SL("Darkening rate"), &eye.speedUp, 0.1f, 10.0f, "%.2f EV/s", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Darkens at this rate until the last stop, then eases exponentially toward the target."));
            numeric_edit::SliderFloat(_SL("Brightening rate"), &eye.speedDown, 0.1f, 10.0f, "%.2f EV/s", ImGuiSliderFlags_AlwaysClamp);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Brightens at this rate until the last stop, then eases exponentially toward the target."));
            if (numeric_edit::SliderFloat(_SL("Low percentile"), &eye.lowPercent, 0.0f, 99.0f, "%.1f%%", ImGuiSliderFlags_AlwaysClamp))
                eye.highPercent = std::max(eye.lowPercent + 1.0f, eye.highPercent);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Excludes the darkest portion of the brightness distribution from metering."));
            if (numeric_edit::SliderFloat(_SL("High percentile"), &eye.highPercent, 1.0f, 100.0f, "%.1f%%", ImGuiSliderFlags_AlwaysClamp))
                eye.lowPercent = std::min(eye.lowPercent, eye.highPercent - 1.0f);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", _SL("Excludes pixels above this brightness percentile from metering."));
            ImGui::EndDisabled();
            ImGui::PopItemWidth();
            if (ImGui::Button(_SL("Reset Eye Adaptation"))) eye = EyeAdaptationSettings{};
            ImGui::TreePop();
        }
    }

    static void DrawPostSettings(RenderSettings& render, const EyeAdaptationStatus& eyeStatus, const RenderViewState& view) {
        if (view.indirectOnly)
            ImGui::TextWrapped("%s", _SL("GI and reflection diagnostics pause bloom and automatic exposure."));
        if (view.unitlessGi)
            ImGui::TextWrapped("%s", _SL("This GI view also bypasses manual exposure and tone mapping."));
        ImGui::BeginDisabled(view.mode != view_mode::Default);
        if (RenderSection("Tone Mapping / ACES")) {
            ImGui::BeginDisabled(view.unitlessGi);
            DrawToneMappingSettings(render);
            ImGui::EndDisabled();
        }
        if (RenderSection("Automatic exposure")) {
            ImGui::BeginDisabled(view.indirectOnly);
            DrawEyeAdaptationSettings(render, eyeStatus);
            ImGui::EndDisabled();
        }
        if (RenderSection("Bloom")) {
            ImGui::BeginDisabled(view.indirectOnly);
            DrawBloomSettings(render);
            ImGui::EndDisabled();
        }
        ImGui::Separator();
        ImGui::Checkbox(_SL("Enable Mosaic Post-Process"), &render.mosaicEnabled);
        ImGui::EndDisabled();
    }

    void EngineUi::DrawRenderSettings(RenderSettings& render, const RenderOverrides& overrides, EditorState& editor,
        const RenderCapabilities& capabilities, const EyeAdaptationStatus& eyeStatus, bool sceneScannerAvailable,
        RenderSystem* renderSys) {
        if (!editor.showRenderSettings) return;
        const numeric_edit::DomainScope domain(numeric_edit::Domain::Scene);
        const auto* saved = scene_numeric_baseline::Render();
        const numeric_edit::BaselineScope baseline(render, saved);
        if (ImGui::Begin(PanelTitle("Render Settings", "RenderSettings").c_str(), &editor.showRenderSettings)) {
            const auto& page = DrawRenderNavigation(render, editor, capabilities, renderSys);
            const auto view = GetRenderViewState(render, editor, capabilities);
            if (view.mode != view_mode::Default) {
                if (ImGui::Button(_SL("Return to Default shading"))) editor.renderMode = view_mode::Default;
                ImGui::SetItemTooltip("%s", _SL("Diagnostic views display their rendering data directly. Return to Default to adjust lighting and post-processing."));
            } else if (editor.rayQueryView != RayQueryView::Off) {
                if (ImGui::Button(_SL("Turn off ray view"))) editor.rayQueryView = RayQueryView::Off;
                ImGui::SetItemTooltip("%s", _SL("Ray view pauses ray-traced lighting. Select Off to resume."));
            }
            ImGui::Separator();
            if (ImGui::BeginChild(std::format("##{}Body", page.id).c_str())) {
                ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.48f);
                switch (page.kind) {
                case RenderPage::Output: DrawOutputSettings(render, editor, renderSys, capabilities, view); break;
                case RenderPage::Geometry: DrawGeometrySettings(render, sceneScannerAvailable, view); break;
                case RenderPage::Lighting: DrawLightingSettings(render, editor, capabilities, view); break;
                case RenderPage::Gi: DrawGiAndSkySettings(render, overrides, editor, capabilities, view); break;
                case RenderPage::Post: DrawPostSettings(render, eyeStatus, view); break;
                case RenderPage::Rays: DrawSharedRaySettings(render, editor, capabilities); break;
                }
                ImGui::PopItemWidth();
            }
            ImGui::EndChild();
        }
        ImGui::End();
    }

    void EngineUi::DrawParticlePanel(RenderSettings& render, EditorState& editor, RenderSystem* renderSys, flecs::entity_t& selected_id) {
        if (!editor.showParticlePanel) return;
        const numeric_edit::DomainScope domain(numeric_edit::Domain::Scene);
        if (!ImGui::Begin(PanelTitle("Particles", "Particles").c_str(), &editor.showParticlePanel)) {
            ImGui::End();
            return;
        }
        if (!renderSys) {
            ImGui::TextDisabled("Renderer unavailable.");
            ImGui::End();
            return;
        }
        ImGui::Checkbox(_SL("Particle System"), &render.particlesEnabled);
        if (!render.particlesEnabled)
            ImGui::TextWrapped("Simulation and rendering are disabled. Parameters can still be edited.");

        static const ParticleSystem* countOwner = nullptr;
        static uint32_t previousCapacity = 0;
        static int newCount = 0;
        auto& particles = renderSys->GetParticles();
        int& selectedParticle = editor.activeParticleIndex;
        if (selectedParticle >= static_cast<int>(particles.size())) selectedParticle = -1;
        if (ImGui::Button(_SL("Add Group"))) {
            renderSys->AddParticleGroup();
            selected_id = 0;
            countOwner = nullptr;
            selectedParticle = static_cast<int>(particles.size()) - 1;
            // A new editor emitter starts independent of the demo's sphere-follow behavior.
            particles[selectedParticle]->setEmitterShape(EmitterShape::Cone);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(selectedParticle < 0);
        if (ImGui::Button(_SL("Delete Group"))) {
            scene_numeric_baseline::ForgetParticle(*particles[selectedParticle]);
            renderSys->RemoveParticleGroup(selectedParticle);
            countOwner = nullptr;
            selectedParticle = -1;
        }
        ImGui::EndDisabled();

        const char* preview = selectedParticle >= 0 ? particles[selectedParticle]->config.name : "Select a particle group";
        if (ImGui::BeginCombo(_SL("Select Particle"), preview)) {
            for (int i = 0; i < static_cast<int>(particles.size()); ++i) {
                ImGui::PushID(i);
                if (ImGui::Selectable(particles[i]->config.name, selectedParticle == i)) { selectedParticle = i; selected_id = 0; }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        if (selectedParticle < 0) {
            ImGui::TextWrapped("Select a group here or click its icon in the scene viewport.");
            ImGui::End();
            return;
        }

        const auto* group = particles[selectedParticle].get();
        const auto* saved = scene_numeric_baseline::Particle(*group);
        auto& config = particles[selectedParticle]->config;
        ImGui::PushID(group);
        const numeric_edit::BaselineScope baseline(config, saved ? &saved->config : nullptr);
        ImGui::InputText(_SL("Name"), config.name, IM_ARRAYSIZE(config.name));
        const bool triggerOwned = renderSys->IsParticleGroupTriggerControlled(selectedParticle);
        const bool sceneOwned = renderSys->IsParticleGroupSceneControlled(selectedParticle);
        ImGui::BeginDisabled(triggerOwned || sceneOwned);
        ImGui::Checkbox(_SL("Visible"), &config.isVisible);
        ImGui::EndDisabled();
        if (triggerOwned) ImGui::TextWrapped("Visibility is controlled by a scene trigger.");
        if (sceneOwned) ImGui::TextWrapped("The scene controls this emitter's visibility, shape, position and direction.");
        ImGui::TextWrapped("Initial size, speed, rotation and lifetime apply to newly spawned particles.");

        // Tie the pending count to the selected group and its current capacity.
        if (countOwner != group || previousCapacity != group->count()) {
            countOwner = group;
            previousCapacity = group->count();
            newCount = static_cast<int>(previousCapacity);
        }
        {
            const int savedCount = saved ? static_cast<int>(saved->count) : 0;
            const numeric_edit::BaselineScope countBaseline(newCount, saved ? &savedCount : nullptr);
            if (numeric_edit::InputInt(_SL("Max Particles"), &newCount) && numeric_edit::WasRestored() &&
                newCount != static_cast<int>(group->count()))
                renderSys->ResizeParticleGroup(selectedParticle, static_cast<uint32_t>(newCount));
        }
        ImGui::BeginDisabled(newCount < 1 || newCount > 100000 || newCount == static_cast<int>(group->count()));
        if (ImGui::Button(_SL("Apply Changes")))
            renderSys->ResizeParticleGroup(selectedParticle, static_cast<uint32_t>(newCount));
        ImGui::EndDisabled();
        if (newCount < 1 || newCount > 100000) ImGui::TextDisabled("Capacity must be 1 - 100000.");

        if (ImGui::CollapsingHeader(_SL("Emitter Settings"), ImGuiTreeNodeFlags_DefaultOpen)) {
            const bool diskEmitter = particles[selectedParticle]->getEmitterShape() == EmitterShape::Disk;
            ImGui::BeginDisabled(diskEmitter);
            ImGui::Checkbox(_SL("Show Debug Wireframe"), &config.particleDebug);
            ImGui::EndDisabled();
            if (diskEmitter) ImGui::TextDisabled("Disk wireframe is not implemented.");
            ImGui::BeginDisabled(sceneOwned);
            const char* shapeNames[] = { "Cone", "Sphere", "Box", "Disk" };
            int currentShape = static_cast<int>(particles[selectedParticle]->getEmitterShape());
            if (ImGui::Combo(_SL("Emitter Shape"), &currentShape, shapeNames, IM_ARRAYSIZE(shapeNames)))
                particles[selectedParticle]->setEmitterShape(static_cast<EmitterShape>(currentShape));
            const bool followsSceneEntity = config.scenePositionControlled;
            ImGui::BeginDisabled(followsSceneEntity);
            numeric_edit::DragFloat3(_SL("Emitter Pos"), &config.emitterPos.x, 0.1f);
            ImGui::EndDisabled();
            if (followsSceneEntity)
                ImGui::TextWrapped("The scene controls this emitter position through an entity attachment.");
            if (currentShape == static_cast<int>(EmitterShape::Cone))
                numeric_edit::SliderFloat(_SL("Cone Spread"), &config.coneSpread, 0.01f, 3.14f);
            if (currentShape == static_cast<int>(EmitterShape::Sphere) || currentShape == static_cast<int>(EmitterShape::Disk))
                numeric_edit::SliderFloat(_SL("Sphere Radius"), &config.sphereRadius, 0.01f, 10.0f);
            if (currentShape == static_cast<int>(EmitterShape::Box))
                numeric_edit::DragFloat3(_SL("Box Area"), &config.boxArea.x, 0.1f, 0.1f, 100.0f);
            if (currentShape == static_cast<int>(EmitterShape::Cone) || currentShape == static_cast<int>(EmitterShape::Disk)) {
                if (numeric_edit::DragFloat3("Emission Direction", &config.emitDir.x, 0.01f, -1.0f, 1.0f) && !numeric_edit::WasRestored())
                    config.emitDir = NormalizeOrFallback(config.emitDir, glm::vec3(0, 1, 0));
            }
            ImGui::EndDisabled();
        }
        if (ImGui::CollapsingHeader(_SL("Physics & Movement"))) {
            numeric_edit::DragFloat3(_SL("Gravity"), &config.gravity.x, 0.001f);
            numeric_edit::DragFloatRange2("Speed (min / max)", &config.speedMin, &config.speedMax, 0.1f, 0.0f, 20.0f);
            numeric_edit::DragFloatRange2("Rotation (min / max)", &config.rotationMin, &config.rotationMax, 1.0f, -360.0f, 360.0f);
        }
        if (ImGui::CollapsingHeader(_SL("Appearance & Color"))) {
            numeric_edit::DragFloatRange2("Size (min / max)", &config.sizeMin, &config.sizeMax, 1.0f, 1.0f, 1000.0f);
            numeric_edit::SliderFloat(_SL("Start Size Scale"), &config.startSizeScale, 0.0f, 10.0f);
            numeric_edit::SliderFloat(_SL("End Size Scale"), &config.endSizeScale, 0.0f, 10.0f);
            numeric_edit::ColorEdit4(_SL("Start Color"), &config.startColor.x, ImGuiColorEditFlags_AlphaBar);
            numeric_edit::ColorEdit4(_SL("End Color"), &config.endColor.x, ImGuiColorEditFlags_AlphaBar);
            bool useTexBool = (config.useTexture != 0);
            if (ImGui::Checkbox(_SL("Use Texture"), &useTexBool)) {
                config.useTexture = useTexBool ? 1 : 0;
            }
            //select texture 选择贴图
            if (useTexBool)
            {
                ImGui::TextDisabled(_SL("Select Texture"));
                ImGui::Spacing();

                std::vector<std::string> texNames = renderSys->GetParticleTextureNames();

                // 遍历所有贴图，生成一个横向排列的图片网格
                for (int i = 0; i < texNames.size(); ++i)
                {
                    const std::string& path = texNames[i];
                    VkDescriptorSet engineDesc = renderSys->GetParticleTextureDescriptor(path);
                    VkDescriptorSet imguiDesc = renderSys->GetImGuiTextureDescriptor(path);

                    if (imguiDesc)
                    {
                        //if this texture is currently selected in the config
                        bool isSelected = (config.textureDescriptor == engineDesc);

                        // 如果被选中，按钮加上背景高亮
                        if (isSelected) {
                            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_Header));
                        }
                        else {
                            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.1f, 0.1f, 0.1f, 0.0f));
                        }

                        // image button 显示贴图按钮
                        if (ImGui::ImageButton(path.c_str(), (ImTextureID)imguiDesc, ImVec2(64, 64))) {
                            config.textureDescriptor = engineDesc;
                        }

                        ImGui::PopStyleColor();

                        // 每行显示 4 个图标，没满 4 个就用 SameLine() 横向排列
                        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + 64.0f + ImGui::GetStyle().FramePadding.x * 2.0f < ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x && i != texNames.size() - 1) {
                            ImGui::SameLine();
                        }
                    }
                }

                ImGui::Spacing();
                ImGui::Separator();

                ImGui::Checkbox(_SL("Animate Atlas"), &config.animateAtlas);
                if (config.animateAtlas) {
                    numeric_edit::SliderInt(_SL("Atlas Cols"), &config.atlasCols, 1, 16);
                    numeric_edit::SliderInt(_SL("Atlas Rows"), &config.atlasRows, 1, 16);
                }
            }



        }
        if (ImGui::CollapsingHeader(_SL("Life Cycle"))) {
            numeric_edit::DragFloatRange2("Lifetime (min / max)", &config.lifeMin, &config.lifeMax, 0.1f, 0.1f, 10.0f);
        }
        ImGui::PopID();
        ImGui::End();
    }

    static flecs::entity CreateEditorDirectionalLight(SceneManager& scene) {
        auto& world = scene.get_world();
        std::string name = "MainSun";
        unsigned suffix = 1;
        while (IsEntityAlive(world.lookup(name.c_str()))) name = "DirectionalLight_" + std::to_string(suffix++);
        return scene.create_light_entity(name.c_str(), LightType::Directional, {1.2f, 0.95f, 0.8f},
            2.5f, glm::mat4(1), 0, NormalizeLightDirection({0.5f, -1.0f, 0.3f}));
    }

    static void DrawEntityLightControls(SceneManager& scene, flecs::entity entity) {
        auto light = entity.get<LightComponent>();
        const auto* saved = scene_numeric_baseline::Entity(entity);
        const numeric_edit::DomainScope domain(numeric_edit::Domain::Scene);
        ImGui::PushID(entity.world().c_ptr());
        ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(entity.id())));
        bool makePrimary = false;
        const bool activePrimary = scene.GetDirectionalLight().entityId == entity.id();
        if (DrawLightInspector(light, activePrimary, makePrimary, saved && saved->light ? &*saved->light : nullptr)) {
            if (makePrimary) scene.get_world().each([&](flecs::entity other, LightComponent& component) {
                if (other.id() != entity.id() && component.primaryDirectional) {
                    component.primaryDirectional = false;
                    other.modified<LightComponent>();
                }
            });
            entity.set<LightComponent>(light);
        }
        ImGui::PopID();
        ImGui::PopID();
    }

    void EngineUi::DrawLightPanel(SceneManager* sceneManager, EditorState& editor) {
        if (!editor.showLightPanel) return;
        if (!ImGui::Begin(PanelTitle("Lighting", "Lighting").c_str(), &editor.showLightPanel)) { ImGui::End(); return; }
        if (!sceneManager) { ImGui::TextDisabled("SceneManager unavailable."); ImGui::End(); return; }
        auto& world = sceneManager->get_world();
        if (ImGui::Button(_SL("Add Directional Light"))) m_selected_light_id = CreateEditorDirectionalLight(*sceneManager).id();
        std::vector<flecs::entity_t> ids;
        world.each([&](flecs::entity entity, LightComponent&) { ids.push_back(entity.id()); });
        if (ids.empty()) { ImGui::TextDisabled("No light entities found."); ImGui::End(); return; }
        auto selected = world.entity(m_selected_light_id);
        if (!IsEntityAlive(selected) || !selected.has<LightComponent>()) { m_selected_light_id = ids.front(); selected = world.entity(m_selected_light_id); }
        if (ImGui::BeginCombo("Light Entity", selected.name().c_str())) {
            for (auto id : ids) {
                auto entity = world.entity(id);
                if (ImGui::Selectable(entity.name().c_str(), id == m_selected_light_id)) { m_selected_light_id = id; selected = entity; }
            }
            ImGui::EndCombo();
        }
        if (selected.has<EntityStatus>()) {
            bool visible = selected.get<EntityStatus>().should_render;
            if (ImGui::Checkbox(_SL("Visible"), &visible)) { selected.get_mut<EntityStatus>().should_render = visible; selected.modified<EntityStatus>(); }
        }
        DrawEntityLightControls(*sceneManager, selected);
        ImGui::TextWrapped("%s", _SL("Select this light in Scene Hierarchy to edit its transform."));
        ImGui::End();
    }
	//camera UI相机调节面板
    void EngineUi::DrawCameraPanel(CameraController& controller, const PlayerState& player, EditorState& editor)
    {
        if (!editor.showCameraPanel) return;
        const numeric_edit::DomainScope domain(numeric_edit::Domain::Workspace);
        if (!ImGui::Begin(PanelTitle("Camera", "Camera").c_str(), &editor.showCameraPanel)) {
            ImGui::End();
            return;
        }
        const CameraState& camera = controller.State();
        const auto* savedEditor = scene_numeric_baseline::Editor();
        const auto* saved = savedEditor ? &savedEditor->sceneCamera.State() : nullptr;
        const bool takenOver = camera.mode == CameraMode::Portal || camera.mode == CameraMode::Cinematic;
        if (camera.mode == CameraMode::Cinematic) ImGui::TextDisabled("Cinematic camera controls the view.");
        else if (camera.mode == CameraMode::Portal) ImGui::TextDisabled("Portal transition controls the view.");
        ImGui::BeginDisabled(takenOver);
        bool follow = camera.thirdPersonMode;
        if (ImGui::Checkbox("Third Person Mode", &follow)) {
            if (follow) controller.RequestFollow();
            else controller.RequestFree();
        }
        bool automaticFov = camera.automaticFov;
        if (ImGui::Checkbox("Automatic FOV", &automaticFov)) controller.UseAutomaticFov(automaticFov);
        float fov = camera.targetFov;
        const numeric_edit::BaselineScope fovBaseline(fov, saved ? &saved->targetFov : nullptr);
        if (numeric_edit::SliderFloat("FOV", &fov, 10.0f, 120.0f, "%.1f deg")) controller.SetFov(fov);
        ImGui::TextDisabled("Current FOV: %.1f degrees", camera.cameraFov);
        ImGui::TextWrapped("Adjusting FOV selects a manual lens. Enable Automatic FOV to follow camera distance and speed.");
        ImGui::EndDisabled();

        const glm::vec3 cameraPos(camera.camera2world[3]);
        ImGui::Text("Camera Pos: %.2f, %.2f, %.2f", cameraPos.x, cameraPos.y, cameraPos.z);
        ImGui::SameLine();
        if (ImGui::SmallButton("Copy##cam")) {
            char text[128];
            snprintf(text, sizeof(text), "glm::vec3(%.2ff, %.2ff, %.2ff)", cameraPos.x, cameraPos.y, cameraPos.z);
            ImGui::SetClipboardText(text);
        }
        ImGui::Text("Player Pos: %.2f, %.2f, %.2f", player.position.x, player.position.y, player.position.z);
        if (camera.thirdPersonMode) {
            ImGui::Text("Follow target: %.2f, %.2f, %.2f", camera.followTargetPos.x, camera.followTargetPos.y, camera.followTargetPos.z);
            ImGui::BeginDisabled(takenOver || player.isExtremeSpeed);
            float yaw = camera.targetYaw, pitch = camera.targetPitch, distance = camera.targetDistance;
            const numeric_edit::BaselineScope yawBaseline(yaw, saved ? &saved->targetYaw : nullptr);
            const numeric_edit::BaselineScope pitchBaseline(pitch, saved ? &saved->targetPitch : nullptr);
            const numeric_edit::BaselineScope distanceBaseline(distance, saved ? &saved->targetDistance : nullptr);
            bool changed = numeric_edit::SliderAngle("Yaw", &yaw, -180.0f, 180.0f);
            changed |= numeric_edit::SliderAngle("Pitch", &pitch, -85.0f, 85.0f);
            changed |= numeric_edit::SliderFloat("Distance", &distance, 2.0f, 70.0f, "%.2f");
            if (changed) controller.SetOrbit(yaw, pitch, distance);
            if (ImGui::Button("Reset Third Person Camera")) controller.SetOrbit(0.0f, 0.0f, 5.0f, true);
            if (changed || ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) controller.HoldAutoAlign();
            ImGui::EndDisabled();
        }
        else if (camera.mode == CameraMode::Free) {
            float position[3], rotation[3], scale[3];
            if (editor_transform::Decompose(camera.camera2world, position, rotation, scale)) {
                float savedPosition[3], savedRotation[3], savedScale[3];
                const bool hasSaved = saved && editor_transform::Decompose(saved->camera2world, savedPosition, savedRotation, savedScale);
                const numeric_edit::BaselineScope positionBaseline(position, hasSaved ? &savedPosition : nullptr);
                const numeric_edit::BaselineScope rotationBaseline(rotation, hasSaved ? &savedRotation : nullptr);
                bool changed = numeric_edit::DragFloat3("Position", position, 0.1f);
                changed |= numeric_edit::DragFloat3("Rotation", rotation, 0.5f);
                if (changed) {
                    const float unitScale[3] = {1.0f, 1.0f, 1.0f};
                    glm::mat4 transform;
                    ImGuizmo::RecomposeMatrixFromComponents(position, rotation, unitScale, glm::value_ptr(transform));
                    controller.SetFreeTransform(transform);
                }
            }
        }

        ImGui::SeparatorText(_SL("Camera Occlusion Cutout"));
        bool occlusionEnabled = camera.occlusionFadeEnabled;
        if (ImGui::Checkbox(_SL("Enable Occlusion Cutout"), &occlusionEnabled))
            controller.SetOcclusionFadeEnabled(occlusionEnabled);
        ImGui::BeginDisabled(!occlusionEnabled || !camera.thirdPersonMode || takenOver);
        float cutoutResponse = camera.occlusionFadeSpeed;
        const numeric_edit::BaselineScope cutoutBaseline(cutoutResponse, saved ? &saved->occlusionFadeSpeed : nullptr);
        if (numeric_edit::SliderFloat(_SL("Cutout Response"), &cutoutResponse, 0.1f, 30.0f, "%.1f"))
            controller.SetOcclusionFadeSpeed(cutoutResponse);
        float targetHeight = camera.occlusionTargetHeight;
        const numeric_edit::BaselineScope heightBaseline(targetHeight, saved ? &saved->occlusionTargetHeight : nullptr);
        if (numeric_edit::SliderFloat(_SL("Target Height"), &targetHeight, 0.0f, 3.0f, "%.2f m"))
            controller.SetOcclusionTargetHeight(targetHeight);
        ImGui::EndDisabled();
        ImGui::End();
    }

	void EngineUi::DrawDebugPanel(EditorState& editor, const RenderStatistics& statistics, const RenderCapabilities& capabilities)
	{
		if (!editor.showDebugPanel) return;



		if (!ImGui::Begin(PanelTitle("Diagnostics", "Diagnostics").c_str(), &editor.showDebugPanel)) {
			ImGui::End();
			return;
		}

        ImGui::SeparatorText("Frame timing");
        const auto& performance = statistics.performance;
        const auto cpu = performance.CpuAverage();
        const bool cpuReady = performance.CpuSampleCount() != 0;
        const bool gpuReady = performance.GpuSampleCount() != 0;
        if (cpuReady && cpu.totalMs > 0.0)
            ImGui::Text("%.1f FPS / %.2f ms", 1000.0 / cpu.totalMs, cpu.totalMs);
        else
            ImGui::TextDisabled("Frame timing: waiting for samples");
        ImGui::TextDisabled("Average: CPU %u / GPU %u frames",
            static_cast<unsigned>(performance.CpuSampleCount()),
            static_cast<unsigned>(performance.GpuSampleCount()));
        if (ImGui::BeginTable("FrameTimingTable", 2, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("Metric", ImGuiTableColumnFlags_WidthStretch, 2.0f);
            ImGui::TableSetupColumn("Time", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            const auto timingRow = [](const char* label, double milliseconds, bool ready, const char* help) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(label);
                if (ImGui::IsItemHovered()) {
                    ImGui::BeginTooltip();
                    ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
                    ImGui::TextUnformatted(help);
                    ImGui::PopTextWrapPos();
                    ImGui::EndTooltip();
                }
                ImGui::TableNextColumn();
                if (ready) ImGui::Text("%.2f ms", milliseconds);
                else ImGui::TextDisabled("N/A");
            };
            timingRow("CPU work", cpu.cpuWorkMs, cpuReady,
                "Frame wall time minus fence wait, image acquisition and presentation call. Includes update, UI, command recording, submission and driver work; not CPU utilization.");
            timingRow("GPU execution", performance.GpuAverageMs(), capabilities.gpuTimestampsSupported && gpuReady,
                "GPU timestamp duration for recently completed graphics frames. Results arrive asynchronously. CPU and GPU overlap, so these times must not be added.");
            timingRow("Frame total", cpu.totalMs, cpuReady,
                "Complete sampled frame wall time, including CPU work and the waits below. Loading and swapchain recreation frames are excluded.");
            timingRow("Fence wait", cpu.fenceWaitMs, cpuReady,
                "CPU time waiting for GPU work to complete before reusing a frame's rendering resources.");
            timingRow("Acquire wait", cpu.acquireWaitMs, cpuReady,
                "CPU time inside swapchain image acquisition, including any wait for an available image.");
            timingRow("Present call", cpu.presentCallMs, cpuReady,
                "CPU time inside the presentation API call. Includes driver work and any blocking; it does not measure GPU completion or display scanout.");
            timingRow("Presentation wait", cpu.acquireWaitMs + cpu.presentCallMs, cpuReady,
                "Combined acquisition and presentation call wall time. Includes driver overhead; this is not a measurement of display latency. Already included in Frame total.");
            ImGui::EndTable();
        }
        if (!capabilities.gpuTimestampsSupported)
            ImGui::TextWrapped("GPU timing unavailable on this device / queue.");
        else if (!gpuReady)
            ImGui::TextDisabled("GPU timing: awaiting completed frame");
        const char* presentMode = "Unknown";
        switch (capabilities.activePresentMode) {
        case 0: presentMode = "Immediate (unlimited)"; break;
        case 1: presentMode = "Mailbox (unlimited)"; break;
        case 2: presentMode = "FIFO (VSync)"; break;
        case 3: presentMode = "FIFO relaxed (adaptive)"; break;
        }
        ImGui::TextWrapped("Present: %s", presentMode);
        if (capabilities.vsyncFallback)
            ImGui::TextWrapped("Unlimited presentation unavailable; using VSync fallback.");
        if (ImGui::CollapsingHeader("How to read timings")) {
            ImGui::TextWrapped("CPU and GPU run in parallel. Do not add their times. GPU values come from recently completed frames; every metric averages up to 120 valid samples.");
            ImGui::TextWrapped("High acquire / present time with low CPU / GPU time often indicates synchronization or a frame cap. Fence wait can indicate GPU back-pressure. Use a Release build when comparing performance.");
        }
        ImGui::Separator();
        ImGui::TextUnformatted("Selection Debug");
        if (editor.renderMode != 0) ImGui::TextDisabled("%s", _SL("Selection wireframes require Default view."));
        ImGui::BeginDisabled(editor.renderMode != 0);
		ImGui::Checkbox("Selection Bounds (AABB)", &editor.debugSelectionBounds);
		ImGui::Checkbox("Collision Shapes", &editor.debugCollisionShapes);
        ImGui::EndDisabled();
		ImGui::Separator();
		ImGui::TextWrapped("Selection Bounds draws the selected body's world-space AABB. Collision Shapes draws the selected body's physics shape wireframe.");
		ImGui::Separator();

        ImGui::SeparatorText("Visibility");
        ImGui::Text("Visible static batches: %u / %u", statistics.frustumCullingVisibleCandidates, statistics.frustumCullingTotalCandidates);
        ImGui::TextWrapped("Indirect draws (main + sun)");
        ImGui::Text("API calls: %u", statistics.indirectCalls);
        ImGui::Text("Commands: %u", statistics.indirectCommands);
        ImGui::Text("Instances: %u", statistics.indirectInstances);
        if (statistics.gpuTasks) {
            const auto& stream = statistics.clusterStream;
            ImGui::Text("Static index buffer: %.1f MiB", double(stream.indexBytes) / 1048576.);
            if (stream.virtualPages) {
                ImGui::Text("LOD pages (%s): %u / %u slots, %u total", stream.diskBacked ? "disk" : "RAM",
                    stream.residentPages, stream.capacityPages, stream.virtualPages);
                ImGui::Text("Requested / missing pages: %u / %u", stream.requestedPages, stream.missingPages);
                ImGui::Text("Uploads / evictions: %u / %u (%.2f MiB)", stream.uploads, stream.evictions,
                    double(stream.uploadBytes) / 1048576.);
                ImGui::Text("Fallback groups / failed pages: %u / %u", stream.pageMisses, stream.failedPages);
            }
            ImGui::Text("Static leaves / LOD groups: %u / %u", statistics.gpuTasks, statistics.gpuLodGroups);
            ImGui::Text("Coarse draws / triangles: %u / %u", statistics.gpuLodDraws, statistics.gpuLodTriangles);
            ImGui::Text("Frustum / Hi-Z rejected: %u / %u", statistics.gpuCulled, statistics.gpuOccluded);
            ImGui::Text("GPU draws / triangles: %u / %u", statistics.gpuDraws, statistics.gpuTriangles);
        }
        const auto& resources = statistics.modelResources;
        if (resources.hlodMeshes) {
            ImGui::Text("HLOD cells: %u", statistics.hlodActiveCells);
            ImGui::Text("Parts: %u -> %u proxies (before culling)", statistics.hlodSourceParts, statistics.hlodProxyDraws);
            ImGui::Text("HLOD meshes: %u / %.1f MiB", resources.hlodMeshes, double(resources.hlodBytes) / (1024.0 * 1024.0));
        }
        if (const auto& sun = statistics.sunShadows; sun.candidates) {
            ImGui::SeparatorText("Sun shadows");
            ImGui::Text("Casters across cascades: %u", sun.candidates);
            ImGui::Text("Receiver rejected: %u", sun.receiverCulled);
            ImGui::Text("Static layers reused: %u / 3", sun.cachedLayers);
            if (sun.gpuCandidates) {
                ImGui::Text("GPU casters: %u", sun.gpuCandidates);
                ImGui::Text("Last sun Hi-Z rejected: %u", sun.gpuOccluded);
                ImGui::Text("Last sun draws / coarse: %u / %u", sun.gpuDraws, sun.gpuLodDraws);
                ImGui::Text("Last sun triangles: %u", sun.gpuTriangles);
            }
        }
        ImGui::SeparatorText("Model resources");
        ImGui::Text("Assets: %u / meshes: %u / textures: %u", resources.assets, resources.meshes, resources.textures);
        ImGui::Text("GPU allocations: %.1f MiB", double(resources.residentBytes) / (1024.0 * 1024.0));
        ImGui::Text("Pending release: %u / %.1f MiB", resources.pendingAssets, double(resources.pendingBytes) / (1024.0 * 1024.0));
        ImGui::Text("Model uploads: %llu", static_cast<unsigned long long>(resources.uploads));
        const char* modes[] = { _SL("Default"), _SL("Mipmaps"), _SL("Depth"), _SL("Derivatives"), _SL("Overdraw"), _SL("Overshading"),
            "AO", "SSR", _SL("Normals"), _SL("Wireframe"), "Albedo", _SL("Shadow") };
        static_assert(IM_ARRAYSIZE(modes) == view_mode::Count);
        editor.renderMode = std::clamp(editor.renderMode, 0, view_mode::Count - 1);
        if (ImGui::BeginCombo(_SL("View Mode"), modes[editor.renderMode])) {
            for (int mode = 0; mode < view_mode::Count; ++mode) {
                const bool available = mode != view_mode::Wireframe || capabilities.wireframeSupported;
                ImGui::BeginDisabled(!available);
                if (ImGui::Selectable(modes[mode], editor.renderMode == mode))
                    editor_viewport::SelectSceneViewMode(editor, mode);
                if (editor.renderMode == mode) ImGui::SetItemDefaultFocus();
                ImGui::EndDisabled();
                if (!available && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", _SL("Wireframe is not supported by this graphics device."));
            }
            ImGui::EndCombo();
        }
        const char* modeHelp[] = {
            "Lit scene with the current rendering settings.",
            "Texture mip level: 0 red, 1 green, 2 blue, 3 yellow, 4 cyan, 5 magenta; colors repeat every 6 levels.",
            "Camera distance on a logarithmic scale: near is black, far is white; empty background is black.",
            "Relative depth change per pixel: horizontal red, vertical green; surfaces parallel to the camera plane are dark.",
            "Covered layers without depth rejection: brighter means more overlap, white at 20 layers.",
            "Layers passing depth in draw order: brighter means more shading, white at 20 layers. This is an estimate, not GPU timing.",
            "AO buffer: white is unoccluded, darker areas are occluded. Uses the selected AO method even when AO is disabled in Default view.",
            "SSR buffer: reflection color weighted by hit confidence. Black means no valid reflection; rough or off-screen surfaces may have no hit. Computed even when SSR is disabled in Default view.",
            "World-space shading normals, including normal maps: X/Y/Z map to R/G/B. Empty pixels are black.",
            "Triangle edges for static and animated meshes. Surfaces are unfilled, so edges behind them may also be visible.",
            "Base-color texture multiplied by the material color, without lighting, AO, shadows or tone mapping.",
            "Directional-light cascaded shadow visibility: white is lit, black is shadowed. Includes cascade blending; spotlight shadows are not shown."
        };
        static_assert(IM_ARRAYSIZE(modeHelp) == view_mode::Count);
        if (editor.renderMode >= 0 && editor.renderMode < IM_ARRAYSIZE(modeHelp))
            ImGui::TextWrapped("%s", _SL(modeHelp[editor.renderMode]));
        if (view_mode::IsBuffer(editor.renderMode))
            ImGui::TextWrapped("%s", _SL("Buffer views use opaque and alpha-cutout geometry, including animated meshes. Transparent blending and display post-processing are omitted."));
        else if (editor.renderMode != 0)
            ImGui::TextWrapped("%s", _SL("Debug views include static and animated meshes; sky, particles, portal views and post-processing are omitted."));

		ImGui::End();
	}

    static void DrawPortalShardInspector(flecs::entity entity, RenderSystem* renderer) {
        auto effect = entity.get<PortalShardEmitter>();
        const auto* saved = scene_numeric_baseline::Entity(entity);
        const numeric_edit::BaselineScope baseline(effect, saved && saved->portalShard ? &*saved->portalShard : nullptr);
        static bool loopPreview = false;
        ImGui::PushID("PortalShardEffect");
        ImGui::SeparatorText(_SL("Portal Shard Effect"));
        ImGui::BeginDisabled(!renderer || !scene_hierarchy::Visible(entity));
        if (ImGui::Button(_SL("Preview Effect"))) renderer->PreviewPortalShards(entity.id(), loopPreview);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!renderer);
        if (ImGui::Button(_SL("Stop Preview"))) renderer->StopPortalShardPreview();
        ImGui::EndDisabled();
        ImGui::Checkbox(_SL("Loop Preview"), &loopPreview);
        ImGui::SameLine();
        bool changed = ImGui::Button(_SL("Reset Effect"));
        if (changed) effect = PortalShardEmitter{};

        changed |= ImGui::Checkbox(_SL("Follow Rider on Portal Open"), &effect.followRider);
        ImGui::TextWrapped("%s", _SL("Preview uses the entity position in Scene Viewport."));
        if (effect.followRider)
            ImGui::TextWrapped("%s", _SL("Spawn distances and shard size scale with the camera. Values are based on a 5 m viewing distance."));
        const auto drag = [&](const char* label, float& value, float minimum, float maximum,
            float speed = 0.025f, const char* format = "%.2f") {
            return numeric_edit::DragFloat(_SL(label), &value, speed, minimum, maximum, format, ImGuiSliderFlags_AlwaysClamp);
        };
        const auto range = [&](const char* label, glm::vec2& value, float minimum, float maximum) {
            return numeric_edit::DragFloatRange2(_SL(label), &value.x, &value.y, 0.025f, minimum, maximum,
                "%.2f", nullptr, ImGuiSliderFlags_AlwaysClamp);
        };
        if (ImGui::TreeNodeEx(_SL("Shard Emission"), ImGuiTreeNodeFlags_DefaultOpen)) {
            using Emitter = PortalShardEmitter;
            changed |= numeric_edit::DragInt(_SL("Shard Count"), &effect.count, 1.0f, 1, Emitter::kMaxCount,
                "%d", ImGuiSliderFlags_AlwaysClamp);
            changed |= drag("World-Locked Fraction", effect.worldLockedFraction, 0.0f, 1.0f, 0.01f);
            changed |= drag("Effect Duration (s)", effect.duration, 0.1f, Emitter::kMaxDuration);
            changed |= drag("Emission Time (s)", effect.emissionDuration, 0, Emitter::kMaxDuration);
            changed |= drag("Fade In (s)", effect.fadeIn, 0, Emitter::kMaxDuration);
            changed |= drag("Fade Out (s)", effect.fadeOut, 0, Emitter::kMaxDuration);
            changed |= range("Spawn Radius (m)", effect.spawnRadius, 0, Emitter::kMaxDistance);
            changed |= range("Spawn Height (m)", effect.spawnHeight, -Emitter::kMaxDistance, Emitter::kMaxDistance);
            changed |= range("Shard Size (m)", effect.size, 0.01f, Emitter::kMaxSize);
            ImGui::TreePop();
        }
        if (ImGui::TreeNode(_SL("Shard Motion"))) {
            using Emitter = PortalShardEmitter;
            changed |= range("Outward Travel (m)", effect.travelDistance, 0, Emitter::kMaxDistance);
            changed |= range("Rise Distance (m)", effect.riseDistance, -Emitter::kMaxDistance, Emitter::kMaxDistance);
            changed |= drag("Expansion Speed", effect.expansionSpeed, 0, Emitter::kMaxSpeed);
            changed |= drag("Orbit Speed (rad/s)", effect.orbitSpeed, -Emitter::kMaxSpeed, Emitter::kMaxSpeed);
            changed |= range("Spin Speed (rad/s)", effect.spinSpeed, -Emitter::kMaxSpeed, Emitter::kMaxSpeed);
            ImGui::TreePop();
        }
        if (ImGui::TreeNode(_SL("Refraction Material"))) {
            auto& material = effect.material;
            changed |= drag("Opacity", material.opacity, 0, 1, 0.005f);
            changed |= drag("Index of Refraction", material.ior, 1, 3, 0.005f);
            changed |= drag("Refraction Strength", material.refraction, 0, 0.5f, 0.001f, "%.3f");
            changed |= drag("Color Dispersion", material.dispersion, 0, 1, 0.005f);
            ImGui::TreePop();
        }
        if (ImGui::TreeNodeEx(_SL("Portal Screen Filter"), ImGuiTreeNodeFlags_DefaultOpen)) {
            changed |= ImGui::Checkbox(_SL("Enable Portal Filter"), &effect.screenFilter.enabled);
            ImGui::BeginDisabled(!effect.screenFilter.enabled);
            changed |= drag("Filter Strength", effect.screenFilter.strength, 0.0f, 1.0f, 0.01f);
            changed |= drag("Filter Fade Out (s)", effect.screenFilter.fadeOut, 0.1f, kPortalFilterMaxFade);
            ImGui::EndDisabled();
            ImGui::TreePop();
        }
        if (ImGui::TreeNodeEx(_SL("Portal Crossing Wave"), ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& wave = effect.crossingWave;
            changed |= ImGui::Checkbox(_SL("Enable Crossing Wave"), &wave.enabled);
            ImGui::BeginDisabled(!wave.enabled);
            changed |= drag("Wave Duration (s)", wave.duration, 0.1f, kPortalWaveMaxDuration);
            changed |= drag("Wave Radius (m)", wave.radius, 1.0f, 150.0f);
            changed |= drag("Wave Width (m)", wave.width, 0.1f, 12.0f);
            changed |= drag("Wave Strength", wave.strength, 0.0f, 1.0f, 0.01f);
            changed |= drag("Wave Texture Scale", wave.textureScale, 0.02f, 2.0f, 0.01f);
            changed |= drag("Ground Lift (m)", wave.groundLift, 0.0f, 2.0f, 0.01f);
            changed |= drag("Ground Slab Thickness (m)", wave.groundThickness, 0.0f, 0.6f, 0.01f);
            ImGui::EndDisabled();
            ImGui::TreePop();
        }
        if (changed && effect.IsValid()) entity.set<PortalShardEmitter>(effect);
        ImGui::PopID();
    }

    static void DrawPortalShardEntities(EditorSceneAdapter& scene, EditorState& editor, const glm::mat4& view) {
        if (ImGui::Button(_SL("Portal Shard Effects"))) ImGui::OpenPopup("PortalShardEffects");
        if (!ImGui::BeginPopup("PortalShardEffects")) return;
        auto& world = scene.Scene()->get_world();
        flecs::entity_t selection = 0;
        world.each([&](flecs::entity entity, const PortalShardEmitter&) {
            ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(entity.id())));
            if (ImGui::Selectable(entity.path().c_str(), scene.Selection() == entity.id())) selection = entity.id();
            ImGui::PopID();
        });
        if (ImGui::Selectable(_SL("Add Portal Shard Effect"))) {
            const auto camera = glm::inverse(view);
            const auto transform = glm::translate(glm::mat4(1.0f), glm::vec3(camera[3] - 15.0f * camera[2]));
            const auto name = scene_hierarchy::UniqueName(world, flecs::entity::null(), "PortalShardEffect");
            PortalShardEmitter effect;
            effect.followRider = false;
            selection = CreatePortalShardEffect(world, name.c_str(), transform, effect).id();
        }
        if (selection != 0) {
            scene.Select(selection);
            editor.activeParticleIndex = -1;
            editor.showEntityInspector = true;
        }
        ImGui::EndPopup();
    }

	void EngineUi::DrawSceneHierarchy(RenderSystem* renderSys, SceneManager* sceneManager, EditorSceneAdapter& editorScene, const glm::mat4& view, const glm::mat4& proj, flecs::entity_t& selected_id, EditorState& editor)
	{
		// 获取当前屏幕分辨率 (Current screen resolution)



		// 🪟 1. Scene Hierarchy Panel (场景层级面板)
		if (editor.showSceneHierarchy)
		{
			// 设置面板的初始位置和大小// Set initial position and size of the panel



			// &editor.showSceneHierarchy，ImGui 会自动在右上角生成关闭按钮 [X]// ImGui will automatically generate a close button [X] in the top right corner when we pass &editor.showSceneHierarchy
			if (ImGui::Begin(PanelTitle("Scene Hierarchy", "SceneHierarchy").c_str(), &editor.showSceneHierarchy))
			{
				if (editorScene.Scene()) {
					// 显示实体总数// Display total entity count
                    if (ImGui::Button(_SL("Add Directional Light"))) {
                        selected_id = CreateEditorDirectionalLight(*editorScene.Scene()).id();
                        editor.activeParticleIndex = -1;
                        editor.showEntityInspector = true;
                    }
                    DrawPortalShardEntities(editorScene, editor, view);
					ImGui::Text(_SL("Total Entities: %d"), editorScene.EntityCount());
					ImGui::Separator();

                    const auto oldSelection = selected_id;
                    const auto error = editor_hierarchy::Draw(editorScene);
                    if (!error.empty()) ShowToast(error);
                    if (selected_id != oldSelection) editor.activeParticleIndex = -1;


					// 拖放目标接收区 (Drag & Drop Target)
					// 从 Content Browser 直接拖拽模型到这个列表中生成// This is the drag & drop target area where we can drop models directly from the Content Browser to spawn them in the scene
					if (ImGui::BeginDragDropTarget()) {
						// 接收Content Browser 设定标签
						if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload("CONTENT_BROWSER_MODEL")) {

							const char* droppedPath = (const char*)payload->Data;

							//计算生成位置：摄像机正前方 15 米处// Calculate spawn position: 15 units in front of the camera
							glm::mat4 invView = glm::inverse(view);
							glm::vec3 camPos = glm::vec3(invView[3]);        // 相机位置
							glm::vec3 camForward = -glm::vec3(invView[2]);   // 相机前向向量

							glm::vec3 spawnPosVec = camPos + camForward * 15.0f;
							spawnPosVec.y = std::max(spawnPosVec.y, 0.0f);   // 强制最低生成在地面，防止掉入虚空

							glm::mat4 spawnTransform = BuildDroppedModelTransform(droppedPath, spawnPosVec);

							// 调用渲染系统加载实体// Call the render system to load the model as a new entity in the scene
							if (renderSys) {
								LogPrint("[DragDrop] Loading model: %s at (%.1f, %.1f, %.1f)\n", droppedPath, spawnPosVec.x, spawnPosVec.y, spawnPosVec.z);
								//renderSys->load_additional_model(droppedPath, false, 100.0f, spawnTransform);
								flecs::entity spawnedEntity = SpawnDroppedModel(renderSys, sceneManager, droppedPath, spawnTransform);
								if (spawnedEntity.is_valid()) {
                                    editorScene.Select(spawnedEntity.id());
                                    editor.activeParticleIndex = -1;
									EngineUi::ShowToast("Model Imported Successfully!");
								}
								else {
									EngineUi::ShowToast("Model Import Failed!");
								}
							}
						}
						ImGui::EndDragDropTarget();
					}

				}
			}
			ImGui::End();
		}



		// 🪟 2. Entity Inspector & ImGuizmo (实体属性检查器 & 3D 交互坐标轴)

        const EditorEntitySnapshot inspected = editorScene.Inspect(selected_id);
        const auto* savedEditor = scene_numeric_baseline::Editor();
        if (selected_id != 0 && !inspected.alive) selected_id = 0;
        if (editor.showEntityInspector && (selected_id == 0 || !editorScene.Scene())) {
            if (ImGui::Begin(PanelTitle("Entity Inspector", "EntityInspector").c_str(), &editor.showEntityInspector)) {
                ImGui::SeparatorText(_SL("Scene Viewport Camera"));
                editor_gizmo::DrawSceneCameraSpeed(editor.sceneCamera, savedEditor);
                ImGui::Spacing();
                ImGui::TextWrapped("Select an entity in the hierarchy or scene viewport to inspect its components.");
                if (editor.activeParticleIndex >= 0 && ImGui::Button("Open Particles")) editor.showParticlePanel = true;
            }
            ImGui::End();
        }

		if (selected_id != 0 && inspected.alive) {
			const EditorEntitySnapshot selectedEntity = inspected;

			// 安全检查：如果选中的实体在上一帧被销毁了，立刻清空选中状态并提前退出
			if (!selectedEntity.alive) {
				selected_id = 0;
				return;
			}

			//属性检查器面板 (Entity Inspector)

			if (editor.showEntityInspector)
			{
				// 设置初始位置在 Hierarchy 的下方// Set initial position below the Hierarchy panel



				if (ImGui::Begin(PanelTitle("Entity Inspector", "EntityInspector").c_str(), &editor.showEntityInspector)) {

					ImGui::TextColored(editor_theme::Color(editor_theme::kText), "[ %s ]", selectedEntity.name.c_str());
					ImGui::Separator();

					// 可见性切换组件// Visibility Toggle Component
                    const auto entity = editorScene.SelectedEntity();
                    const auto* saved = scene_numeric_baseline::Entity(entity);
                    const bool isCamera = entity.has<GameCameraComponent>();
                    s_AnimationEditor.Inspector(entity);
                    if (ImGui::CollapsingHeader(_SL("Scene Viewport Camera")))
                        editor_gizmo::DrawSceneCameraSpeed(editor.sceneCamera, savedEditor);
                    const numeric_edit::DomainScope domain(numeric_edit::Domain::Scene);
                    ImGui::PushID(entity.world().c_ptr());
                    ImGui::PushID(reinterpret_cast<void*>(static_cast<uintptr_t>(entity.id())));
                    float savedPosition[3], savedRotation[3], savedScale[3];
                    const bool hasSavedTransform = saved && editor_transform::Decompose(saved->transform,
                        savedPosition, savedRotation, savedScale);
                    if (!isCamera) {
                        static flecs::entity_t renameId = 0;
                        static char name[1024] = {};
                        static std::string lastName;
                        if (renameId != selected_id || lastName != selectedEntity.name) {
                            renameId = selected_id;
                            lastName = selectedEntity.name;
                            std::snprintf(name, sizeof(name), "%s", lastName.c_str());
                        }
                        ImGui::InputText("Name", name, sizeof(name));
                        if (ImGui::IsItemDeactivatedAfterEdit()) {
                            if (!editorScene.Rename(selected_id, name)) ShowToast(editorScene.Error());
                            lastName = editorScene.Inspect(selected_id).name;
                            std::snprintf(name, sizeof(name), "%s", lastName.c_str());
                        }
                        if (selectedEntity.parent != 0) ImGui::TextDisabled("Transform is relative to parent.");
                        if (selectedEntity.group) ImGui::TextDisabled("Group: transforms and visibility affect children.");
                    }
                    if (entity.has<LightComponent>()) DrawEntityLightControls(*editorScene.Scene(), entity);
                    if (entity.has<PortalShardEmitter>()) DrawPortalShardInspector(entity, renderSys);
                    if (isCamera && renderSys) {
                        DrawGameCameraInspector(entity, renderSys->GetGameCameraState(), saved && saved->camera ? &*saved->camera : nullptr);
                        auto& camera = entity.get_mut<GameCameraComponent>();
                        if (camera.settings.mode == CameraMode::Free) {
                            ImGui::SeparatorText(_SL("Camera Transform"));
                            float position[3], rotation[3], scale[3];
                            if (editor_transform::Decompose(camera.freeTransform, position, rotation, scale)) {
                                const numeric_edit::BaselineScope positionBaseline(position, hasSavedTransform ? &savedPosition : nullptr);
                                const numeric_edit::BaselineScope rotationBaseline(rotation, hasSavedTransform ? &savedRotation : nullptr);
                                ImGui::BeginDisabled(IsGameCameraTakenOver(renderSys->GetGameCameraState()));
                                bool changed = numeric_edit::DragFloat3(_SL("Position (XYZ)"), position, 0.1f);
                                changed |= numeric_edit::DragFloat3(_SL("Rotation (Pitch Yaw Roll)"), rotation, 0.5f);
                                ImGui::EndDisabled();
                                if (changed) {
                                    const float unitScale[3] = {1, 1, 1};
                                    glm::mat4 transform;
                                    ImGuizmo::RecomposeMatrixFromComponents(position, rotation, unitScale, glm::value_ptr(transform));
                                    editorScene.SetTransform(selected_id, transform);
                                }
                            }
                        } else {
                            const glm::vec3 position(selectedEntity.transform[3]);
                            ImGui::Text("Position: %.2f, %.2f, %.2f", position.x, position.y, position.z);
                            ImGui::TextWrapped("%s", _SL("Follow mode computes the transform from the player. Switch to Free Camera to edit position and rotation."));
                        }
                    }
					if (!isCamera && selectedEntity.alive) {
						bool visible = selectedEntity.visible;
						if (ImGui::Checkbox(_SL("Visible"), &visible))
							editorScene.SetVisible(selected_id, visible);
					}

					// 变换组件 (LocalTransform)
                    if (!isCamera && selectedEntity.hasTransform) {
                            glm::mat4 localTransform = selectedEntity.transform;
                            bool canEditTransform = m_current_inspected_id == selectedEntity.id;
                            if (!canEditTransform || !ImGui::IsAnyItemActive())
                                canEditTransform = SyncTransformCache(selectedEntity.id, localTransform);
                            if (!canEditTransform) {
                                ImGui::TextWrapped("This transform has zero scale, shear or invalid values and cannot be edited as TRS.");
                            }
                            if (canEditTransform) {
                            const numeric_edit::BaselineScope positionBaseline(m_ui_translation, hasSavedTransform ? &savedPosition : nullptr);
                            const numeric_edit::BaselineScope rotationBaseline(m_ui_rotation, hasSavedTransform ? &savedRotation : nullptr);
                            const numeric_edit::BaselineScope scaleBaseline(m_ui_scale, hasSavedTransform ? &savedScale : nullptr);

							bool is_modified = false;

							// UI 输入控件// UI input controls for Position, Rotation, Scale
							ImGui::Text(_SL("Position (XYZ)"));
							if (numeric_edit::DragFloat3("##Pos", m_ui_translation, 0.1f)) is_modified = true;

							ImGui::Text(_SL("Rotation (Pitch Yaw Roll)"));
							if (numeric_edit::DragFloat3("##Rot", m_ui_rotation, 1.0f)) is_modified = true;

							ImGui::Text(_SL("Scale (XYZ)"));
							if (numeric_edit::DragFloat3("##Scl", m_ui_scale, 0.1f)) is_modified = true;

							// 快速镜像按钮 (Mirror Buttons)
							ImGui::TextColored(editor_theme::Color(editor_theme::kMuted), "Mirror:");
							ImGui::SameLine();
							if (ImGui::Button("Flip X")) { m_ui_scale[0] = -m_ui_scale[0]; is_modified = true; }
							ImGui::SameLine();
							if (ImGui::Button("Flip Y")) { m_ui_scale[1] = -m_ui_scale[1]; is_modified = true; }
							ImGui::SameLine();
							if (ImGui::Button("Flip Z")) { m_ui_scale[2] = -m_ui_scale[2]; is_modified = true; }


							if (is_modified) {
								ImGuizmo::RecomposeMatrixFromComponents(
									m_ui_translation, m_ui_rotation, m_ui_scale,
									glm::value_ptr(localTransform)
								);
								editorScene.SetTransform(selected_id, localTransform);
							}

						}
					}

					ImGui::Separator();

                    if (renderSys && entity.has<MeshComponent>() && entity.has<MaterialComponent>() &&
                        ImGui::CollapsingHeader(_SL("PBR Material"))) {
                        auto material = entity.get<MaterialComponent>();
                        if (const auto* source = renderSys->GetSourceMaterial(material.materialIndex)) {
                            if (DrawMaterialInspector(*source, material.instance, saved ? &saved->material : nullptr))
                                entity.set<MaterialComponent>(material);
                        } else ImGui::TextDisabled("%s", _SL("Source material unavailable."));
                    }

					// 删除按钮// Delete Button
                    ImGui::BeginDisabled(isCamera);
					if (ImGui::Button(_SL("Delete Entity"), ImVec2(-1, 0))) {
						editorScene.Destroy(selected_id);
					}
					// 键盘快捷键删除 (Delete 键)
					if (!isCamera && selectedEntity.alive &&
						ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
						!(editor.showGameUiEditor && UIEditorWindow::WantsKeyboardCapture()) &&
						ImGui::IsKeyPressed(ImGuiKey_Delete) &&
						!ImGui::GetIO().WantTextInput) {
						editorScene.Destroy(selected_id);
					}
                    ImGui::EndDisabled();
                    ImGui::PopID();
                    ImGui::PopID();
				}
				ImGui::End();
			}



		}
	}

	void EngineUi::DrawAudioPanel(EditorState& editor, AudioSystem* audioSystem)
	{
		if (!editor.showAudioPanel) return;
        const numeric_edit::DomainScope domain(numeric_edit::Domain::Workspace);



		if (!ImGui::Begin(PanelTitle("Audio", "Audio").c_str(), &editor.showAudioPanel)) {
			ImGui::End();
			return;
		}

		if (!audioSystem) {
			ImGui::TextUnformatted("AudioSystem is not connected.");
			ImGui::End();
			return;
		}

		float masterVolume = audioSystem->GetMasterVolume();
        const auto* saved = scene_numeric_baseline::Audio(audioSystem);
        const numeric_edit::BaselineScope masterBaseline(masterVolume, saved ? &saved->masterVolume : nullptr);
		if (numeric_edit::SliderFloat("Master Volume", &masterVolume, 0.0f, 1.0f, "%.2f")) {
			audioSystem->SetMasterVolume(masterVolume);
		}

		ImGui::Separator();
		ImGui::TextUnformatted("Loaded Sounds");

		const auto soundNames = audioSystem->GetSoundNames();
		if (soundNames.empty()) {
			ImGui::TextDisabled("No sounds loaded.");
			ImGui::End();
			return;
		}

		for (const std::string& name : soundNames) {
			ImGui::PushID(name.c_str());

			if (ImGui::TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
				const scene_numeric_baseline::SoundValues* savedSound = nullptr;
				if (saved) {
					const auto found = saved->sounds.find(name);
					if (found != saved->sounds.end()) savedSound = &found->second;
				}
				float volume = audioSystem->GetVolume(name);
				const numeric_edit::BaselineScope volumeBaseline(volume, savedSound ? &savedSound->volume : nullptr);
				if (numeric_edit::SliderFloat("Volume", &volume, 0.0f, 1.0f, "%.2f")) {
					audioSystem->SetVolume(name, volume);
				}

				float pitch = audioSystem->GetPitch(name);
				const numeric_edit::BaselineScope pitchBaseline(pitch, savedSound ? &savedSound->pitch : nullptr);
				if (numeric_edit::SliderFloat("Pitch", &pitch, 0.25f, 3.0f, "%.2f")) {
					audioSystem->SetPitch(name, pitch);
				}

				if (ImGui::Button("Play Loop")) {
					audioSystem->PlayLoop(name);
				}
				ImGui::SameLine();
				if (ImGui::Button("Stop")) {
					audioSystem->Stop(name);
				}

				ImGui::TreePop();
			}

			ImGui::PopID();
		}

		ImGui::End();
	}

    void EngineUi::DrawMainMenuBar(RenderSystem* renderSys, SceneManager* sceneManager, EditorState& editor, RenderSettings& render, const RenderCapabilities& capabilities, bool& appRunning, EditorPlayController* play) {
        if (!editor.showEngineUi || !appRunning) return;
        const auto showPlayTransition = [](const char* message) {
            ShowToast(message);
            // The next frame may block on scene initialization: show full opacity now.
            s_ToastTimer = TOAST_DURATION - 0.2f;
        };
        EditorProjectActions* project = renderSys ? &renderSys->ProjectActions() : nullptr;
        const auto* packaging = project && project->packageStatus ? &project->packageStatus() : nullptr;
        if (packaging && s_PackageWindow.tracking && !packaging->Running()) {
            s_PackageWindow.tracking = false;
            ShowToast(GamePackageWindow::StepText(packaging->step));
            LogPrintf("[Package] %s\n", packaging->step == GamePackageStatus::Complete
                ? packaging->output.c_str() : packaging->error.c_str());
        }
        const bool hasCatalog = project && (project->genericScene || !project->scenes.empty());
        const bool documentScene = project && static_cast<bool>(project->saveProject);
        const std::string snapshotPath = project && !project->snapshotFile.empty()
            ? project->snapshotFile : "Assets/MySceneSave.json";
        const auto reportError = [&](const std::string& error) {
            if (project) project->error = error;
            LogPrintf("[Project] %s\n", error.c_str());
            ShowToast(error);
            editor.showConsole = true;
        };
        const bool localPlay = project && project->startLocalPlay && project->stopLocalPlay && project->pollLocalPlay;
        const auto pair = localPlay ? project->pollLocalPlay() : LocalPlayStatus{};
        if (!pair.error.empty()) reportError(pair.error);
        const bool activePair = pair.step != LocalPlayStatus::Idle;
        const bool allowPair = activePair ? pair.step != LocalPlayStatus::Stopping :
            (!play || (!play->IsPlaying() && play->PendingCommand() == EditorPlayController::Command::None));
        const auto togglePair = [&] {
            try {
                if (activePair) project->stopLocalPlay();
                else if (auto error = project->startLocalPlay(); !error.empty()) reportError(error);
                else ShowToast(_SL("Starting two local game windows..."));
            } catch (const std::exception& error) { reportError(error.what()); }
        };
        const auto openProject = [&](const std::string& path, const std::string& sceneId = {}) {
            if (path.empty()) return;
            if (play && play->IsPlaying()) {
                ShowToast("Stop Play mode before opening another project");
                return;
            }
            if (!project || !project->openProject) {
                reportError("This host does not support opening projects.");
                return;
            }
            if (hasCatalog) {
                s_WorkspaceDialog.Request(WorkspaceChange::OpenProject, path, sceneId);
                return;
            }
            try {
                const std::string error = project->openProject(path, sceneId);
                if (!error.empty()) reportError(error);
                else appRunning = false; // The host rebuilds only after this Application is destroyed.
            }
            catch (const std::exception& error) { reportError(error.what()); }
        };
        const auto browseProject = [&]() {
            if (play && play->IsPlaying()) return;
            try {
                openProject(ChooseProjectFile(project ? project->projectFile : std::string{}));
            }
            catch (const std::exception& error) { reportError(error.what()); }
        };
        const auto showSaveResult = [&](const char* message) {
            ShowToast(capabilities.skybox.loading && !render.environment.atmosphere.enabled
                ? _SL("Saved with the active skybox. Save again after the new skybox loads.") : message);
        };
        const auto checkpoint = [&] {
            scene_numeric_baseline::Capture(sceneManager, renderSys, &editor);
            numeric_edit::Checkpoint(numeric_edit::Domain::Scene);
            numeric_edit::Checkpoint(numeric_edit::Domain::Workspace);
        };
        const auto snapshot = [&](bool save) -> bool {
            if (play && play->IsPlaying()) {
                ShowToast("Stop Play mode before saving or loading the editable scene");
                return false;
            }
            try {
                const bool ok = save ? SaveProject(sceneManager, renderSys, snapshotPath)
                                     : LoadProject(sceneManager, renderSys, snapshotPath);
                if (ok && save) {
                    scene_numeric_baseline::Capture(nullptr, nullptr, &editor);
                    numeric_edit::Checkpoint(numeric_edit::Domain::Workspace);
                    showSaveResult("Scene snapshot saved");
                }
                else ShowToast(ok ? "Scene snapshot loaded" : "Snapshot failed - see Console");
                if (!ok) editor.showConsole = true;
                return ok;
            }
            catch (const std::exception& error) { reportError(error.what()); }
            return false;
        };
        const auto saveProject = [&](bool saveAs) -> bool {
            if (play && play->IsPlaying()) {
                ShowToast("Stop Play mode before saving the editable project");
                return false;
            }
            if (!documentScene || (saveAs && !project->genericScene)) return false;
            try {
                const auto path = saveAs || project->projectFile.empty()
                    ? ChooseSaveProjectFile(project->projectFile) : project->projectFile;
                if (path.empty()) return false;
                const auto document = CaptureSceneDocument(*sceneManager, *renderSys);
                const auto error = project->saveProject(path, document);
                if (!error.empty()) reportError(error);
                else {
                    checkpoint();
                    LogPrintf("[Project] Saved project: %s\n", project->projectFile.c_str());
                    showSaveResult(project->genericScene ? _SL("Project and scene saved") : _SL("Scene saved"));
                    return true;
                }
            }
            catch (const std::exception& error) { reportError(error.what()); }
            return false;
        };
        const auto newProject = [&]() {
            if (!project || !project->closeProject) return;
            if (hasCatalog) {
                s_WorkspaceDialog.Request(WorkspaceChange::CloseProject);
            }
            else {
                project->closeProject();
                appRunning = false;
            }
        };
        // UI authoring owns its own save shortcut. Do not handle project keys while typing.
        if (!ImGui::GetIO().WantTextInput && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) &&
            !(editor.showGameUiEditor && UIEditorWindow::WantsKeyboardCapture()) && ImGui::GetIO().KeyCtrl) {
            if (ImGui::IsKeyPressed(ImGuiKey_S, false)) {
                if (documentScene) saveProject(ImGui::GetIO().KeyShift);
                else if (!ImGui::GetIO().KeyShift) snapshot(true);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_O, false)) {
                if (ImGui::GetIO().KeyShift) {
                    if (!documentScene) snapshot(false);
                }
                else if (project && project->openProject) browseProject();
            }
        }
        const float playIconSize = ImGui::GetFontSize() * 2.0f;
        const float playIconPadding = ImGui::GetFontSize() / 6.0f;
        // Reserve enough bar height for the blueprint detail to remain readable.
        if (play) ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
            ImVec2(ImGui::GetStyle().FramePadding.x,
                (playIconSize + playIconPadding * 2.0f - ImGui::GetFontSize()) * 0.5f));
        if (!ImGui::BeginMainMenuBar()) {
            if (play) ImGui::PopStyleVar();
            return;
        }
        if (ImGui::BeginMenu(_SL("File"))) {
            if (ImGui::MenuItem(_SL("New Project"), nullptr, false,
                project && static_cast<bool>(project->closeProject) && (!play || !play->IsPlaying()))) {
                newProject();
            }
            if (ImGui::MenuItem(_SL("Open Project..."), "Ctrl+O", false, project && static_cast<bool>(project->openProject) && (!play || !play->IsPlaying()))) browseProject();
            if (project && !project->exampleProjectFile.empty()) {
                if (ImGui::MenuItem(_SL("Open Example Project"), nullptr, false, static_cast<bool>(project->openProject) && (!play || !play->IsPlaying())))
                    openProject(project->exampleProjectFile);
            }
            const bool canOpenRecent = project && project->openProject && project->listRecentProjects &&
                (!play || (!play->IsPlaying() && play->PendingCommand() == EditorPlayController::Command::None));
            if (ImGui::BeginMenu(_SL("Recent Open"), canOpenRecent)) {
                if (!s_RecentProjects) s_RecentProjects = project->listRecentProjects();
                if (s_RecentProjects->empty()) ImGui::TextDisabled("%s", _SL("No recent projects"));
                for (const auto& recent : *s_RecentProjects) {
                    ImGui::PushID(recent.path.c_str());
                    if (!recent.error.empty()) {
                        ImGui::MenuItem(recent.name.c_str(), _SL("Unavailable"), false, false);
                    } else if (recent.scenes.size() > 1) {
                        if (ImGui::BeginMenu(recent.name.c_str())) {
                            for (const auto& scene : recent.scenes) {
                                ImGui::PushID(scene.id.c_str());
                                if (ImGui::MenuItem(scene.name.c_str(), scene.id == recent.startupScene ? _SL("Startup") : nullptr))
                                    openProject(recent.path, scene.id);
                                ImGui::PopID();
                            }
                            ImGui::EndMenu();
                        }
                    } else if (ImGui::MenuItem(recent.name.c_str())) {
                        openProject(recent.path);
                    }
                    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                        ImGui::BeginTooltip();
                        ImGui::TextUnformatted(recent.path.c_str());
                        if (!recent.error.empty()) ImGui::TextUnformatted(recent.error.c_str());
                        ImGui::EndTooltip();
                    }
                    ImGui::PopID();
                }
                ImGui::EndMenu();
            } else s_RecentProjects.reset();
            if (ImGui::MenuItem(_SL("Close Project"), nullptr, false,
                project && !project->projectFile.empty() && static_cast<bool>(project->closeProject) && (!play || !play->IsPlaying()))) {
                try {
                    newProject();
                }
                catch (const std::exception& error) { reportError(error.what()); }
            }
            ImGui::Separator();
            const bool canSave = !play || (!play->IsPlaying() && play->PendingCommand() == EditorPlayController::Command::None);
            if (documentScene) {
                if (ImGui::MenuItem(project->genericScene ? _SL("Save Project") : _SL("Save Scene"), "Ctrl+S", false, canSave))
                    saveProject(false);
                if (project->genericScene && ImGui::MenuItem(_SL("Save Project As..."), "Ctrl+Shift+S", false, canSave))
                    saveProject(true);
                ImGui::TextDisabled("%s", project->projectFile.empty() ? _SL("Unsaved project") : project->projectFile.c_str());
            }
            else {
                if (ImGui::MenuItem(_SL("Save Scene Snapshot"), "Ctrl+S", false, canSave)) snapshot(true);
                if (ImGui::MenuItem(_SL("Load Scene Snapshot"), "Ctrl+Shift+O", false, canSave)) snapshot(false);
                ImGui::TextDisabled("%s", snapshotPath.c_str());
            }
            if (hasCatalog) {
                ImGui::Separator();
                if (!project->activeScene.empty())
                    ImGui::Text(_SL("Current scene  %s"), SceneName(*project, project->activeScene));
                if (!project->startupScene.empty())
                    ImGui::TextDisabled(_SL("Startup scene  %s"), SceneName(*project, project->startupScene));
                if (project->newScene && ImGui::MenuItem(_SL("New Scene..."), nullptr, false, canSave))
                    s_WorkspaceDialog.Request(WorkspaceChange::NewScene);
                if (ImGui::BeginMenu(_SL("Open Scene"), canSave && project->openScene && !project->scenes.empty())) {
                    for (const auto& entry : project->scenes) {
                        const bool current = entry.id == project->activeScene;
                        const char* tag = entry.id == project->startupScene ? _SL("Startup") : nullptr;
                        ImGui::PushID(entry.id.c_str());
                        if (ImGui::MenuItem(entry.name.c_str(), tag, current, !current))
                            s_WorkspaceDialog.Request(WorkspaceChange::OpenScene, entry.id);
                        ImGui::PopID();
                    }
                    ImGui::EndMenu();
                }
                if (project->saveSceneAs && ImGui::MenuItem(_SL("Save Scene As..."), nullptr, false, canSave))
                    s_WorkspaceDialog.Request(WorkspaceChange::SaveSceneAs);
                if (project->setStartupScene && ImGui::MenuItem(_SL("Set as Startup Scene"), nullptr, false, canSave &&
                    !project->projectFile.empty() && project->activeScene != project->startupScene)) {
                    try {
                        const auto error = project->setStartupScene();
                        if (error.empty()) ShowToast(_SL("Startup scene updated"));
                        else reportError(error);
                    }
                    catch (const std::exception& error) { reportError(error.what()); }
                }
            }
            ImGui::Separator();
            if (ImGui::MenuItem(_SL("Exit Engine"), "F4")) appRunning = false;
            ImGui::EndMenu();
        } else s_RecentProjects.reset();
        if (ImGui::BeginMenu(_SL("Project"))) {
            ImGui::TextUnformatted(project && !project->projectName.empty() ? project->projectName.c_str() : "Unsaved scene project");
            if (project && !project->projectFile.empty()) ImGui::TextWrapped("%s", project->projectFile.c_str());
            ImGui::Separator();
            if (play) {
                if (ImGui::MenuItem("Play in Editor", nullptr, false, play->Available() && !play->IsPlaying()) && play->RequestPlay()) showPlayTransition("Starting play session...");
                if (ImGui::MenuItem(play->IsPaused() ? "Resume" : "Pause", nullptr, false, play->IsPlaying())) play->RequestPause();
                if (ImGui::MenuItem("Stop", nullptr, false, play->IsPlaying()) && play->RequestStop()) showPlayTransition("Stopping play session...");
                ImGui::Separator();
            }
            if (ImGui::MenuItem("Run Saved Project in Separate Window", nullptr, false,
                project && !project->projectFile.empty() && static_cast<bool>(project->runProject) && (!play || !play->IsPlaying()))) {
                try {
                    const std::string error = project->runProject();
                    if (!error.empty()) reportError(error);
                    else ShowToast("Project started in a separate game window");
                }
                catch (const std::exception& error) { reportError(error.what()); }
            }
            if (localPlay && ImGui::MenuItem(activePair ? _SL("Stop Local Match") : _SL("Local Match (2 Windows)"),
                nullptr, false, allowPair)) togglePair();
            if (packaging && ImGui::MenuItem(_SL("Package Game..."), nullptr, false, !project->projectFile.empty()))
                s_PackageWindow.Show(*project);
            if (project && project->genericScene) {
                ImGui::TextWrapped("%s", _SL("Play runs the current scene. A separate window runs the saved startup scene."));
            } else {
                ImGui::TextWrapped("Play runs inside Game Viewport. Stop restores the editable scene, including unsaved changes.");
                ImGui::TextWrapped("The separate window command loads the saved project. Save before launching it to include edits.");
            }
            ImGui::EndMenu();
        }
        if (packaging && packaging->Running() && ImGui::MenuItem(GamePackageWindow::StepText(packaging->step)))
            s_PackageWindow.Show(*project);
        if (ImGui::BeginMenu(_SL("Window"))) {
            if (ImGui::MenuItem("Scene Viewport")) editor.focusSceneViewport = true;
            if (play && ImGui::MenuItem("Game Viewport")) editor.focusGameViewport = true;
            ImGui::Separator();
            ImGui::MenuItem(_SL("Scene Hierarchy"), nullptr, &editor.showSceneHierarchy);
            ImGui::MenuItem(_SL("Entity Inspector"), nullptr, &editor.showEntityInspector);
            ImGui::MenuItem(_SL("Assets"), nullptr, &editor.showContentBrowser);
            ImGui::MenuItem(_SL("Console"), nullptr, &editor.showConsole);
            ImGui::Separator();
            ImGui::MenuItem(_SL("Render Settings"), nullptr, &editor.showRenderSettings);
            ImGui::MenuItem(_SL("Lighting"), nullptr, &editor.showLightPanel);
            ImGui::MenuItem(_SL("Camera"), nullptr, &editor.showCameraPanel);
            ImGui::MenuItem(_SL("Particles"), nullptr, &editor.showParticlePanel);
            ImGui::MenuItem(_SL("Animation Editor"), nullptr, &s_AnimationEditor.open);
            ImGui::MenuItem(_SL("Audio"), nullptr, &editor.showAudioPanel);
            ImGui::MenuItem(_SL("Diagnostics"), nullptr, &editor.showDebugPanel);
            ImGui::MenuItem("Frame Graph", nullptr, &editor.showFrameGraph);
            ImGui::Separator();
            if (ImGui::BeginMenu(_SL("Game UI Tools"))) {
                ImGui::MenuItem(_SL("Game UI Editor"), nullptr, &editor.showGameUiEditor);
                ImGui::MenuItem(_SL("Runtime UI Debug"), nullptr, &editor.showRuntimeUiDebugPanel);
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(_SL("View"))) {
            if (!project || !project->openProject)
                ImGui::MenuItem(_SL("Engine UI"), "F1", &editor.showEngineUi);
            ImGui::MenuItem(_SL("Neutral Viewport Background"), nullptr, &editor.editorViewportBackdrop, editor.renderMode == 0);
            ImGui::MenuItem(_SL("Show Viewport Skybox"), nullptr, &editor.editorViewportSkybox, editor.renderMode == 0);
            ImGui::MenuItem(_SL("Viewport Grid"), nullptr, &editor.editorViewportGrid, editor.renderMode == 0);
            if (editor.renderMode != 0) ImGui::TextDisabled("%s", _SL("Available in default render mode"));
            ImGui::Separator();
            if (ImGui::BeginMenu("Scene Gizmos")) {
                editor_gizmo::DrawVisibilityOptions(editor.gizmos, editor.showPlayerCameraIcon,
                    editor.showPlayerCameraFrustum, editor.playerCameraFrustumUseFarClip,
                    editor.playerCameraFrustumPreviewDistance);
                ImGui::EndMenu();
            }
            ImGui::Separator();
            if (ImGui::MenuItem(_SL("Reset Editor Layout"))) {
                editor.showSceneHierarchy = editor.showEntityInspector = editor.showContentBrowser = true;
                editor.showConsole = editor.showRenderSettings = true;
                editor.showLightPanel = editor.showCameraPanel = editor.showAudioPanel = false;
                editor.showDebugPanel = editor.showParticlePanel = editor.showRuntimeUiDebugPanel = false;
                editor.showGameUiEditor = false;
                editor.showFrameGraph = editor.freezeFrameGraph = false;
                s_ResetEditorLayout = true;
            }
            if (ImGui::BeginMenu(_SL("Language"))) {
                if (ImGui::MenuItem("English", nullptr, Translator::CurrentLanguage == Language::English)) Translator::SetLanguage(Language::English);
                if (ImGui::MenuItem("Chinese", nullptr, Translator::CurrentLanguage == Language::Chinese)) Translator::SetLanguage(Language::Chinese);
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        const std::string rendererMenu = std::string(_SL("Renderer")) + " · " + RenderPathLabel(render.path) + "###RendererMenu";
        if (ImGui::BeginMenu(rendererMenu.c_str())) {
            for (const auto path : {RenderPath::Forward, RenderPath::Deferred, RenderPath::PathTracing}) {
                if (ImGui::MenuItem(RenderPathLabel(path), nullptr, render.path == path)) SelectRenderPath(render, editor, path);
            }
            if (IsSceneDiagnosticActive(editor))
                ImGui::TextDisabled("%s", _SL("Choosing a renderer returns Scene Viewport to Default."));
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(_SL("Help"))) {
            ImGui::TextUnformatted("Steer Engine Editor");
            ImGui::Separator();
            if (!project || !project->openProject) ImGui::TextUnformatted("F1: switch editor / game view");
            else ImGui::TextUnformatted("Play: run in Game Viewport. Pause: freeze simulation. Stop: return to editing.");
            ImGui::TextUnformatted("W / E / R: translate / rotate / scale in viewport");
            ImGui::TextUnformatted("Q: select. F: frame selection. Ctrl+drag: snap.");
            ImGui::TextUnformatted("Scene toolbar: World/Local, snap steps, component Gizmos.");
            ImGui::TextUnformatted("Click Game to capture mouse. Shift+F1 releases it. Middle mouse toggles capture unless used by the game.");
            ImGui::TextUnformatted("Drag models from Assets into the scene.");
            ImGui::TextUnformatted("Window: open panels. View: reset docking layout.");
            ImGui::EndMenu();
        }
        if (play) {
            const float controlsWidth = (playIconSize + playIconPadding * 2.0f) * 3.0f
                + ImGui::GetStyle().ItemSpacing.x * 2.0f;
            ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + ImGui::GetStyle().ItemSpacing.x,
                (ImGui::GetWindowWidth() - controlsWidth) * 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(playIconPadding, playIconPadding));
            const auto iconButton = [&](const char* id, const char* path, const char* fallback) {
                const VkDescriptorSet icon = renderSys ? renderSys->GetContentBrowserThumbnail(path) : VK_NULL_HANDLE;
                if (icon != VK_NULL_HANDLE) {
                    // The shared texture uploader flips source rows; restore their UI orientation.
                    return ImGui::ImageButton(id, (ImTextureID)icon,
                        ImVec2(playIconSize, playIconSize), ImVec2(0, 1), ImVec2(1, 0));
                }
                // Keep controls usable if an external asset package lacks the editor icons.
                ImGui::PushID(id);
                const bool clicked = ImGui::Button(fallback,
                    ImVec2(playIconSize + playIconPadding * 2.0f, playIconSize + playIconPadding * 2.0f));
                ImGui::PopID();
                return clicked;
            };
            ImGui::BeginDisabled(!play->Available() || play->IsPlaying());
            if (iconButton("##EditorPlay", "Assets/Icons/Editor/start.png", ">") && play->RequestPlay()) showPlayTransition("Starting play session...");
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(play->Available() ? "Play: run this project in Game Viewport" : "Play: open a runnable project first");
            ImGui::SameLine();
            ImGui::BeginDisabled(!play->IsPlaying());
            if (play->IsPaused()) ImGui::PushStyleColor(ImGuiCol_Button,
                editor_theme::Mix(editor_theme::kPaper, editor_theme::kAccent, 0.24f));
            if (iconButton("##EditorPause",
                play->IsPaused() ? "Assets/Icons/Editor/start.png" : "Assets/Icons/Editor/pause.png",
                play->IsPaused() ? ">" : "||")) play->RequestPause();
            if (play->IsPaused()) ImGui::PopStyleColor();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(play->IsPaused() ? "Resume: continue the play session" : "Pause: freeze the play session");
            ImGui::SameLine();
            if (iconButton("##EditorStop", "Assets/Icons/Editor/stop.png", "[]") && play->RequestStop()) showPlayTransition("Stopping play session...");
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Stop: discard runtime changes and return to the editable scene");
            if (play->PendingCommand() == EditorPlayController::Command::Play ||
                play->PendingCommand() == EditorPlayController::Command::Stop) {
                ImGui::SameLine();
                ImGui::TextUnformatted(play->PendingCommand() == EditorPlayController::Command::Play ? "Loading..." : "Stopping...");
            }
            else if (play->IsPlaying()) {
                ImGui::SameLine();
                ImGui::TextUnformatted(play->IsPaused() ? "Paused" : "Playing");
            }
            else if (!play->Error().empty()) {
                ImGui::SameLine();
                ImGui::TextColored(ImVec4(0.85f, 0.2f, 0.15f, 1.0f), "Play failed");
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", play->Error().c_str());
            }
            if (localPlay) {
                ImGui::SameLine();
                ImGui::BeginDisabled(!allowPair);
                const char* label = activePair ? _SL("Stop 2P") : "2P";
                if (ImGui::Button(label)) togglePair();
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s", activePair ? _SL("Close both test windows") :
                        _SL("Run the saved scene in two windows and connect them locally"));
                if (activePair) {
                    ImGui::SameLine();
                    ImGui::TextUnformatted(pair.step == LocalPlayStatus::Starting ? _SL("Connecting...") :
                        pair.step == LocalPlayStatus::Stopping ? _SL("Closing...") : _SL("Connected locally"));
                }
            }
        }
        ImGui::EndMainMenuBar();
        if (play) ImGui::PopStyleVar();

        if (!appRunning) return;
        if (packaging && s_PackageWindow.open) {
            if (s_PackageWindow.projectFile != project->projectFile) s_PackageWindow.Show(*project);
            const bool editable = !play || (!play->IsPlaying() && play->PendingCommand() == EditorPlayController::Command::None);
            s_PackageWindow.Draw(*project, *packaging, editable, [&] {
                return documentScene ? saveProject(false) : snapshot(true);
            });
        }
        if (project && s_WorkspaceDialog.action != WorkspaceChange::None) {
            DrawWorkspaceDialog(*project, [&](bool saveCurrent) {
                if (play && (play->IsPlaying() || play->PendingCommand() != EditorPlayController::Command::None)) return false;
                if (saveCurrent && !(documentScene ? saveProject(false) : snapshot(true))) return false;
                const auto& dialog = s_WorkspaceDialog;
                try {
                    std::string error;
                    switch (dialog.action) {
                    case WorkspaceChange::OpenProject: error = project->openProject(dialog.target, dialog.sceneId); break;
                    case WorkspaceChange::CloseProject: project->closeProject(); break;
                    case WorkspaceChange::OpenScene: error = project->openScene(dialog.target); break;
                    case WorkspaceChange::NewScene: error = project->newScene(dialog.name); break;
                    case WorkspaceChange::SaveSceneAs:
                        error = project->saveSceneAs(dialog.name, CaptureSceneDocument(*sceneManager, *renderSys));
                        break;
                    default: return false;
                    }
                    if (!error.empty()) { reportError(error); return false; }
                    if (dialog.action == WorkspaceChange::SaveSceneAs) {
                        checkpoint();
                        showSaveResult(_SL("Scene copy saved"));
                    } else
                        appRunning = false; // The host changes worlds after the frame ends.
                    return true;
                }
                catch (const std::exception& error) { reportError(error.what()); return false; }
            });
            return;
        }

        const auto errorTitle = PanelTitle("Project Error", "EditorProjectError");
        if (project && !project->error.empty() && !ImGui::IsPopupOpen(errorTitle.c_str()))
            ImGui::OpenPopup(errorTitle.c_str());
        if (ImGui::BeginPopupModal(errorTitle.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 560.0f);
            ImGui::TextUnformatted(project ? project->error.c_str() : "Project action failed.");
            ImGui::PopTextWrapPos();
            if (ImGui::Button(_SL("OK"), ImVec2(100.0f, 0.0f))) {
                if (project) project->error.clear();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }

    void EngineUi::ResetForNewProject() {
        scene_numeric_baseline::Reset();
        numeric_edit::ResetAll();
        s_CustomGameSize.reset();
        ResetFrameGraphPanel();
        s_WorkspaceDialog = {};
        s_PackageWindow = {};
        s_AnimationEditor = {};
        s_RecentProjects.reset();
        s_ResetEditorLayout = false;
        s_CurrentDirectory = "Assets";
        std::snprintf(s_NewFolderName, sizeof(s_NewFolderName), "%s", "NewFolder");
        s_CreateFolderError.clear();
        s_GameViewportDrawList = nullptr;
        s_GameViewportVisible = false;
        s_GameViewportPos = ImVec2(0.0f, 0.0f);
        s_GameViewportSize = ImVec2(1280.0f, 720.0f);
        s_GameViewportPixelExtent = {};
        s_SceneViewportDrawList = nullptr;
        s_SceneViewportPos = ImVec2(0.0f, 0.0f);
        s_SceneViewportSize = ImVec2(1280.0f, 720.0f);
        s_SceneViewportPixelExtent = {};
        m_current_inspected_id = 0;
        m_selected_light_id = 0;
        s_ParticleIconTexId = VK_NULL_HANDLE;
        s_ToastMessage.clear();
        s_ToastTimer = 0.0f;
    }

	VkDescriptorSet EngineUi::s_ParticleIconTexId = VK_NULL_HANDLE;



#endif
} // namespace engine

