#include "blender_scene.hpp"
#include <iostream>
#include <cmath>
#include <limits>
#include <stdexcept>
using namespace freej::blender;
int main(int argc,char** argv) {
    int checks=0;
    auto check=[&](bool ok){++checks;if(!ok)throw std::runtime_error("snapshot assertion "+std::to_string(checks));};
    try {
        check(argc==2);Scene scene;std::string error;check(scene.open(argv[1],error));
        const auto generation=scene.generation();const auto clip=scene.clips()[0].id,part=scene.parts()[0].id;
        const auto before=scene.pose_evaluations();
        check(scene.sample_snapshot(generation,clip,{},.5)==.5);
        check(scene.pose_evaluations()==before+1);check(std::abs(scene.pose(part)->position[0]-.5)<.00002);
        PartControls control;control.position[0]=42;
        check(scene.sample_snapshot(generation,clip,{{part.index,control}},.5)==.5);
        check(scene.pose_evaluations()==before+2);check(scene.pose(part)->position[0]==42);
        scene.sample_snapshot(generation,clip,{},.5);
        check(scene.pose_evaluations()==before+3);check(std::abs(scene.pose(part)->position[0]-.5)<.00002);
        auto rejects=[&](std::uint64_t gen,std::optional<Handle> id,std::map<std::uint32_t,PartControls> controls,double time) {
            const auto pose=*scene.pose(part);const auto count=scene.pose_evaluations();bool rejected=false;
            try{scene.sample_snapshot(gen,id,controls,time);}catch(const std::invalid_argument&){rejected=true;}
            check(rejected);check(scene.pose_evaluations()==count);check(scene.pose(part)->position==pose.position);check(scene.selected_clip()==clip);
        };
        rejects(generation+1,clip,{},.5);rejects(generation,Handle{generation+1,0,Handle::Kind::clip},{},.5);
        rejects(generation,clip,{{99999,control}},.5);
        control.scale[2]=std::numeric_limits<double>::quiet_NaN();rejects(generation,clip,{{part.index,control}},.5);
        rejects(generation,clip,{},-1);rejects(generation,clip,{},std::numeric_limits<double>::infinity());
        const auto immediate=scene.pose_evaluations();control={};control.position[0]=8;
        check(scene.set_controls(part,control,error));check(scene.pose_evaluations()==immediate+1);check(scene.pose(part)->position[0]==8);
        check(scene.clear_controls(part,error));check(scene.pose_evaluations()==immediate+2);
        std::cout<<"snapshot "<<checks<<" checks passed; 1 executed, 0 failed, 0 skipped\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
