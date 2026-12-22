#pragma once

#include "Projects/Badminton/Match.hpp"

namespace badminton {

// RacketContact samples in metres. Keep the two rigs distinct so using the
// far player's serve marker in a near-player view is observable.
inline Profiles duelFixture() {
    Profiles profiles{{
        {{ {{},0,1.6f}, {{.871f,1.587f,-.880f},.5f,1.2f}, {{.728f,1.442f,-.909f},.2f,.467f},
           {{.781f,.621f,-.872f},11.f/60,.50f}, {{-.641f,1.307f,-.946f},11.f/60,.50f},
           {{.454f,2.235f,-.469f},11.f/60,.65f}, {{.451f,.957f,-.916f},11.f/60,.5f} }},
        {{ {{},0,1.6f}, {{.839f,1.491f,-.831f},.5f,1.2f}, {{.703f,1.359f,-.861f},.2f,.467f},
           {{.752f,.565f,-.828f},11.f/60,.50f}, {{-.626f,1.229f,-.891f},11.f/60,.50f},
           {{.433f,2.112f,-.443f},11.f/60,.65f}, {{.442f,.881f,-.874f},11.f/60,.5f} }}
    }};
    for (auto& rig : profiles) {
        rig[int(Motion::SwitchStance)].duration=20.f/60;
        for (bool high : {false,true}) {
            for (Guard guard : {Guard::Left,Guard::Right,Guard::Up}) {
                for (bool heavy : {false,true}) {
                    auto& clip=rig[int(directMotion(guard,heavy,high))];
                    clip.center=guard==Guard::Left ? glm::vec3(-.695f,.995f,-.910f)
                              : guard==Guard::Right ? glm::vec3(.772f,1.016f,-.980f)
                              : heavy ? rig[int(Motion::Overhead)].center : glm::vec3(.469f,1.669f,-.981f);
                    clip.hit=(heavy ? 14.f : 10.f)/60;
                    clip.duration=(guard==Guard::Up ? (heavy ? 41.f : 24.f) : (heavy ? 36.f : 25.f))/60;
                    clip.sweep.fill(clip.center);
                }
                rig[int(attackMotion(guard,high))]=rig[int(directMotion(guard,guard==Guard::Up,high))];
            }
        }
    }
    return profiles;
}

} // namespace badminton
